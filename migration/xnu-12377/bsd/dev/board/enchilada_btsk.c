/*
 * The Skywalk channel iOS's bluetoothd reaches the Bluetooth controller by. Its HCI transport is "H4BC": a PF_SYSTEM socket
 * on the kernel control com.apple.uart.sk.bluetooth (hakios.bthci.c), from which it asks for a channel's UUID
 * (getsockopt 0x40105412), and then os_channel_create()s the channel, syncs its rings and waits for them on a kqueue. On a
 * phone the other end is Apple's IOSkywalkFamily, a kernel pipe (NEXUS_TYPE_KERNEL_PIPE) whose "driver" is the Bluetooth
 * UART's; here this file is its provider, made by bsd/skywalk/nexus/kpipe/nx_kpipe_loopback.c's pattern:
 *   user TX ring  -> sync_tx -> the H4 bytes of each packet go to the bridge (hakios_bthci_from_host)
 *   controller    -> hakios_btsk_deliver -> a queue -> sync_rx puts them in the user's RX ring, one H4 packet a slot
 *
 * Taken from HakiOS's MediaTek branch (oosexgang/hakios-xnu-kernel, branch mtk: xnu/files/bsd/dev/redwood_btsk.c, the
 * Infinix Hot 20, where iOS 16.5's bluetoothd reached PoweredOn through it); only the names and the log are this tree's.
 */
#include <kern/locks.h>
#include <kern/kalloc.h>
#include <libkern/libkern.h>
#include <sys/systm.h>
#include <sys/random.h>
#include <sys/sysctl.h>
#include <skywalk/os_skywalk_private.h>

extern void hakios_bt_say(const char *format, ...) __printflike(1, 2);
extern bool hakios_bthci_from_host(const uint8_t *bytes, unsigned length);
void hakios_btsk_init(void);
bool hakios_btsk_uuid(uuid_t out);
void hakios_btsk_deliver(const uint8_t *bytes, unsigned length);

static LCK_GRP_DECLARE(btsk_lck_grp, "hakios-btsk");
static LCK_MTX_DECLARE(btsk_lock, &btsk_lck_grp);

#define BTSK_RXQ        65536u
#define BTSK_FRAMES     256u
#define BTSK_FRAME_MAX  4096u
static uint8_t btsk_rxq[BTSK_RXQ];
static unsigned btsk_rxq_head, btsk_rxq_count;
static uint16_t btsk_frame_lengths[BTSK_FRAMES];
static unsigned btsk_frame_head, btsk_frame_count;
static uint32_t btsk_rx_dropped;

SYSCTL_DECL(_kern_hakios);
SYSCTL_UINT(_kern_hakios, OID_AUTO, bt_skywalk_rx_dropped_bytes, CTLFLAG_RD | CTLFLAG_LOCKED,
    &btsk_rx_dropped, 0, "whole HCI frames dropped before the iOS Skywalk receive ring, in bytes");

static nexus_controller_t btsk_ncd;
static uuid_t btsk_dom_uuid, btsk_prov_uuid, btsk_nx_uuid;
static bool btsk_ready;
static uintptr_t btsk_nx_ctx;
static kern_channel_ring_t btsk_txring, btsk_rxring;
static kern_pbufpool_t btsk_tx_pp, btsk_rx_pp;
static uint32_t btsk_said;

#define SAY(...) do { if (btsk_said < 60) { btsk_said++; hakios_bt_say(__VA_ARGS__); } } while (0)

static errno_t
btsk_dom_init(__unused kern_nexus_domain_provider_t domprov)
{
	return 0;
}

static void
btsk_dom_fini(__unused kern_nexus_domain_provider_t domprov)
{
}

static errno_t
btsk_pre_connect(__unused kern_nexus_provider_t nxprov, proc_t p, kern_nexus_t nexus, nexus_port_t port,
    kern_channel_t channel, void **ch_ctx)
{
	errno_t error = kern_nexus_get_pbufpool(nexus, &btsk_tx_pp, &btsk_rx_pp);

	SAY("btsk: the channel: pre_connect by pid %d, port %u: packet pools %p %p (%d)\n", proc_pid(p), port, btsk_tx_pp,
	    btsk_rx_pp, error);
	if (error == 0) {
		*ch_ctx = channel;
	}
	return error;
}

static errno_t
btsk_connected(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, __unused kern_channel_t channel)
{
	SAY("btsk: the channel: connected\n");
	return 0;
}

static void
btsk_pre_disconnect(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, __unused kern_channel_t channel)
{
	SAY("btsk: the channel: pre_disconnect\n");
}

static void
btsk_disconnected(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, __unused kern_channel_t channel)
{
	SAY("btsk: the channel: disconnected\n");
}

static errno_t
btsk_ring_init(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, __unused kern_channel_t channel,
    kern_channel_ring_t ring, boolean_t is_tx_ring, void **ring_ctx)
{
	lck_mtx_lock(&btsk_lock);
	if (is_tx_ring) {
		btsk_txring = ring;
	} else {
		btsk_rxring = ring;
	}
	lck_mtx_unlock(&btsk_lock);
	*ring_ctx = ring;
	SAY("btsk: the channel: %s ring made\n", is_tx_ring ? "TX" : "RX");
	return 0;
}

static void
btsk_ring_fini(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, kern_channel_ring_t ring)
{
	lck_mtx_lock(&btsk_lock);
	if (ring == btsk_txring) {
		btsk_txring = NULL;
	} else if (ring == btsk_rxring) {
		btsk_rxring = NULL;
	}
	lck_mtx_unlock(&btsk_lock);
}

static errno_t
btsk_slot_init(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, __unused kern_channel_ring_t ring,
    channel_slot_t slot, __unused uint32_t slot_id, struct kern_slot_prop **slot_prop_addr, void **pslot_ctx)
{
	*slot_prop_addr = NULL;
	*pslot_ctx = slot;
	return 0;
}

static void
btsk_slot_fini(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, __unused kern_channel_ring_t ring,
    __unused channel_slot_t slot, __unused uint32_t slot_id)
{
}

/* the user's packets (H4, one a slot) to the bridge */
static errno_t
btsk_sync_tx(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, kern_channel_ring_t ring, __unused uint32_t flags)
{
	kern_channel_slot_t slot = kern_channel_get_next_slot(ring, NULL, NULL), last = NULL;
	static uint32_t said_sync_tx;

	if (said_sync_tx++ < 24) {
		SAY("btsk: sync_tx called (%u slots from ring %p)\n", said_sync_tx, (void *)ring);
	}

	while (slot != NULL) {
		kern_packet_t ph = kern_channel_slot_get_packet(ring, slot);

		if (ph != 0) {
			uint8_t bytes[BTSK_FRAME_MAX];
			unsigned n = 0;
			bool whole = true;

			for (kern_buflet_t buf = kern_packet_get_next_buflet(ph, NULL); buf != NULL;
			    buf = kern_packet_get_next_buflet(ph, buf)) {
				uint8_t *base = kern_buflet_get_data_address(buf);
				unsigned length = kern_buflet_get_data_length(buf);
				unsigned offset = kern_buflet_get_data_offset(buf);
				unsigned limit = kern_buflet_get_data_limit(buf);

				if (base == NULL || offset > limit || length > limit - offset || length > sizeof(bytes) - n) {
					whole = false;
					break;
				}
				memcpy(bytes + n, base + offset, length);
				n += length;
			}
			if (whole && n > 0) {
				/* Leave this slot and its packet owned by iOS until the bridge has room. */
				if (!hakios_bthci_from_host(bytes, n)) break;
			} else {
				SAY("btsk: TX slot could not be copied as one H4 packet (%u bytes copied)\n", n);
			}
			(void)kern_channel_slot_detach_packet(ring, slot, ph);
			if (btsk_tx_pp != NULL) {
				kern_pbufpool_free(btsk_tx_pp, ph);
			}
		}
		last = slot;
		slot = kern_channel_get_next_slot(ring, slot, NULL);
	}
	if (last != NULL) {
		kern_channel_advance_slot(ring, last);
	}
	(void)kern_channel_reclaim(ring);
	return 0;
}

/* the controller's bytes to the user's ring, an H4 packet a slot (hakios_btsk_deliver is given whole packets) */
static errno_t
btsk_sync_rx(__unused kern_nexus_provider_t nxprov, __unused kern_nexus_t nexus, kern_channel_ring_t ring, __unused uint32_t flags)
{
	kern_channel_slot_t slot, last = NULL;

	(void)kern_channel_reclaim(ring);
	slot = kern_channel_get_next_slot(ring, NULL, NULL);
	lck_mtx_lock(&btsk_lock);
	while (slot != NULL && btsk_frame_count > 0 && btsk_rx_pp != NULL) {
		kern_packet_t ph = 0;
		kern_buflet_t buf;
		uint8_t *base;
		unsigned room, n = btsk_frame_lengths[btsk_frame_head];

		if (kern_pbufpool_alloc_nosleep(btsk_rx_pp, 1, &ph) != 0 || ph == 0) {
			SAY("btsk: the channel: no packet for an RX slot\n");
			break;
		}
		buf = kern_packet_get_next_buflet(ph, NULL);
		base = buf != NULL ? kern_buflet_get_data_address(buf) : NULL;
		room = buf != NULL ? kern_buflet_get_data_limit(buf) : 0;
		if (base == NULL || room == 0) {
			kern_pbufpool_free(btsk_rx_pp, ph);
			break;
		}
		if (n > room) {
			/* A truncated H4 packet would corrupt the transport stream. */
			btsk_rx_dropped += n;
			btsk_rxq_head = (btsk_rxq_head + n) % BTSK_RXQ;
			btsk_rxq_count -= n;
			btsk_frame_head = (btsk_frame_head + 1) % BTSK_FRAMES;
			btsk_frame_count--;
			kern_pbufpool_free(btsk_rx_pp, ph);
			SAY("btsk: RX frame of %u bytes exceeds slot room %u; dropped whole frame\n", n, room);
			continue;
		}
		for (unsigned i = 0; i < n; i++) {
			base[i] = btsk_rxq[(btsk_rxq_head + i) % BTSK_RXQ];
		}
		(void)kern_buflet_set_data_offset(buf, 0);
		(void)kern_buflet_set_data_length(buf, (uint16_t)n);
		(void)kern_packet_finalize(ph);
		if (kern_channel_slot_attach_packet(ring, slot, ph) != 0) {
			kern_pbufpool_free(btsk_rx_pp, ph);
			break;
		}
		btsk_rxq_head = (btsk_rxq_head + n) % BTSK_RXQ;
		btsk_rxq_count -= n;
		btsk_frame_head = (btsk_frame_head + 1) % BTSK_FRAMES;
		btsk_frame_count--;
		last = slot;
		slot = kern_channel_get_next_slot(ring, slot, NULL);
	}
	lck_mtx_unlock(&btsk_lock);
	if (last != NULL) {
		kern_channel_advance_slot(ring, last);
	}
	return 0;
}

/* The bridge drained a full TX queue: wake iOS so its next sync retries the retained slot. */
void
hakios_btsk_tx_ready(void)
{
	kern_channel_ring_t ring;
	lck_mtx_lock(&btsk_lock);
	ring = btsk_txring;
	lck_mtx_unlock(&btsk_lock);
	if (ring != NULL) (void)kern_channel_notify(ring, 0);
}

/* what the controller sent; wakes the user's ring */
void
hakios_btsk_deliver(const uint8_t *bytes, unsigned length)
{
	kern_channel_ring_t ring;

	lck_mtx_lock(&btsk_lock);
	if (!btsk_ready) {
		lck_mtx_unlock(&btsk_lock);
		return;
	}
	if (length == 0 || length > BTSK_FRAME_MAX || length > BTSK_RXQ - btsk_rxq_count ||
	    btsk_frame_count == BTSK_FRAMES) {
		btsk_rx_dropped += length;              /* a whole packet or nothing: half of one would lose the stream's framing */
		lck_mtx_unlock(&btsk_lock);
		return;
	}
	for (unsigned i = 0; i < length; i++) {
		btsk_rxq[(btsk_rxq_head + btsk_rxq_count) % BTSK_RXQ] = bytes[i];
		btsk_rxq_count++;
	}
	btsk_frame_lengths[(btsk_frame_head + btsk_frame_count) % BTSK_FRAMES] = (uint16_t)length;
	btsk_frame_count++;
	ring = btsk_rxring;
	lck_mtx_unlock(&btsk_lock);
	if (ring != NULL) {
		(void)kern_channel_notify(ring, 0);
	}
}

/* the channel's UUID, for bluetoothd's getsockopt; false until the nexus is made */
bool
hakios_btsk_uuid(uuid_t out)
{
	if (!btsk_ready) {
		return false;
	}
	uuid_copy(out, btsk_nx_uuid);
	return true;
}

void
hakios_btsk_init(void)
{
	nexus_attr_t nxa = NULL;
	errno_t error;
	struct kern_nexus_domain_provider_init dom_init = {
		.nxdpi_version = KERN_NEXUS_DOMAIN_PROVIDER_CURRENT_VERSION,
		.nxdpi_flags = 0,
		.nxdpi_init = btsk_dom_init,
		.nxdpi_fini = btsk_dom_fini,
	};
	struct kern_nexus_provider_init prov_init = {
		.nxpi_version = KERN_NEXUS_DOMAIN_PROVIDER_CURRENT_VERSION,
		.nxpi_flags = NXPIF_VIRTUAL_DEVICE,
		.nxpi_pre_connect = btsk_pre_connect,
		.nxpi_connected = btsk_connected,
		.nxpi_pre_disconnect = btsk_pre_disconnect,
		.nxpi_disconnected = btsk_disconnected,
		.nxpi_ring_init = btsk_ring_init,
		.nxpi_ring_fini = btsk_ring_fini,
		.nxpi_slot_init = btsk_slot_init,
		.nxpi_slot_fini = btsk_slot_fini,
		.nxpi_sync_tx = btsk_sync_tx,
		.nxpi_sync_rx = btsk_sync_rx,
		.nxpi_tx_doorbell = NULL,
	};
	struct kern_nexus_init nx_init = {
		.nxi_version = KERN_NEXUS_CURRENT_VERSION,
		.nxi_flags = 0,
		.nxi_tx_pbufpool = NULL,
		.nxi_rx_pbufpool = NULL,
	};

	read_random(&btsk_nx_ctx, sizeof(btsk_nx_ctx));
	error = kern_nexus_register_domain_provider(NEXUS_TYPE_KERNEL_PIPE, (const uint8_t *)"hakios_bt", &dom_init, sizeof(dom_init),
	    &btsk_dom_uuid);
	if (error != 0) {
		hakios_bt_say("btsk: the channel: domain provider: %d\n", error);
		return;
	}
	if ((error = kern_nexus_controller_create(&btsk_ncd)) != 0) {
		hakios_bt_say("btsk: the channel: controller: %d\n", error);
		return;
	}
	if ((error = kern_nexus_attr_create(&nxa)) != 0) {
		hakios_bt_say("btsk: the channel: attributes: %d\n", error);
		return;
	}
	(void)kern_nexus_attr_set(nxa, NEXUS_ATTR_ANONYMOUS, 1);
	(void)kern_nexus_attr_set(nxa, NEXUS_ATTR_TX_RINGS, 1);
	(void)kern_nexus_attr_set(nxa, NEXUS_ATTR_RX_RINGS, 1);
	(void)kern_nexus_attr_set(nxa, NEXUS_ATTR_TX_SLOTS, 64);
	(void)kern_nexus_attr_set(nxa, NEXUS_ATTR_RX_SLOTS, 64);
	(void)kern_nexus_attr_set(nxa, NEXUS_ATTR_SLOT_BUF_SIZE, BTSK_FRAME_MAX);
	error = kern_nexus_controller_register_provider(btsk_ncd, btsk_dom_uuid, (const uint8_t *)"com.apple.nexus.hakios_bt", &prov_init,
	    sizeof(prov_init), nxa, &btsk_prov_uuid);
	kern_nexus_attr_destroy(nxa);
	if (error != 0) {
		hakios_bt_say("btsk: the channel: provider: %d\n", error);
		return;
	}
	error = kern_nexus_controller_alloc_provider_instance(btsk_ncd, btsk_prov_uuid, (const void *)btsk_nx_ctx, NULL, &btsk_nx_uuid, &nx_init);
	if (error != 0) {
		hakios_bt_say("btsk: the channel: instance: %d\n", error);
		return;
	}
	lck_mtx_lock(&btsk_lock);
	btsk_ready = true;
	lck_mtx_unlock(&btsk_lock);
	{
		uuid_string_t text;

		uuid_unparse_upper(btsk_nx_uuid, text);
		hakios_bt_say("btsk: the Skywalk kernel pipe %s is up\n", text);
	}
}
