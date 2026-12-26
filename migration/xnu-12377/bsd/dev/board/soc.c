/*
 * What the drivers of one Qualcomm SoC share while each starts its own part beside the others: the
 * mailbox to the always-on processor (one message at a time), the allocation of items in the shared
 * memory (whose hardware lock both the Wi-Fi and the audio DSP take under the same number, so it does not
 * keep the two apart), RPMh's sequencer (TCS 0 of the RSC), and a free match register and context of the
 * SMMU, found and taken. hakios_wifi.c, hakios_adsp.c, hakios_sound.c and hakios_camera.c use them.
 */
#include <kern/locks.h>
#include <pexpert/pexpert.h>

static LCK_GRP_DECLARE(hakios_soc_lock_group, "hakios-soc");

LCK_MTX_DECLARE(hakios_aop_mailbox_lock, &hakios_soc_lock_group);
LCK_MTX_DECLARE(hakios_smem_alloc_lock, &hakios_soc_lock_group);
LCK_MTX_DECLARE(hakios_rsc_lock, &hakios_soc_lock_group);
LCK_MTX_DECLARE(hakios_smmu_lock, &hakios_soc_lock_group);

/* SDM845 rail-vote coordination retained from the Enchilada platform. */
#define HAKIOS_RPMH_CLIENTS 3
#define RPMH_SHARED_SLOTS 4
static struct {
	uint32_t address;
	uint32_t wish[HAKIOS_RPMH_CLIENTS];
} rpmh_shared[RPMH_SHARED_SLOTS];

uint32_t
hakios_rpmh_shared(unsigned client, uint32_t address, uint32_t value)
{
	unsigned s, free = RPMH_SHARED_SLOTS;
	uint32_t top = 0;
	static int shared = -1;
	if (shared < 0) {
		uint32_t on = 1;
		(void)PE_parse_boot_argn("rpmh_shared", &on, sizeof(on));
		shared = on != 0;
	}
	if (!shared || client >= HAKIOS_RPMH_CLIENTS || address == 0)
		return value;
	for (s = 0; s < RPMH_SHARED_SLOTS && rpmh_shared[s].address != address; s++) {
		if (rpmh_shared[s].address == 0 && free == RPMH_SHARED_SLOTS)
			free = s;
	}
	if (s == RPMH_SHARED_SLOTS) {
		if (free == RPMH_SHARED_SLOTS)
			return value;
		s = free;
		rpmh_shared[s].address = address;
	}
	rpmh_shared[s].wish[client] = value;
	for (unsigned c = 0; c < HAKIOS_RPMH_CLIENTS; c++)
		top = rpmh_shared[s].wish[c] > top ? rpmh_shared[s].wish[c] : top;
	return top;
}
