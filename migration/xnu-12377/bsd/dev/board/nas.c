/*
 * Small QMI NAS parser. Wire IDs and TLVs follow libqmi's qmi-service-nas.json:
 * Serving System (0x24), Get Signal Info (0x4f), Signal Info indication (0x51).
 * It only consumes reports. It never changes modem registration or radio power.
 */
#include <sys/board/nas.h>
#include <sys/systm.h>
#include <sys/board/qrtr.h>

static uint16_t
le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint8_t
bars_for(int16_t dbm)
{
	if (dbm < -120) return 1;
	if (dbm < -110) return 2;
	if (dbm < -100) return 3;
	return 4;
}

static void
nas_operator_name(char *name, size_t capacity, const uint8_t *bytes, size_t length)
{
	static const uint16_t alphabet[128] = {
		'@', 0x00a3, '$', 0x00a5, 0x00e8, 0x00e9, 0x00f9, 0x00ec,
		0x00f2, 0x00c7, '\n', 0x00d8, 0x00f8, '\r', 0x00c5, 0x00e5,
		0x0394, '_', 0x03a6, 0x0393, 0x039b, 0x03a9, 0x03a0, 0x03a8,
		0x03a3, 0x0398, 0x039e, 0, 0x00c6, 0x00e6, 0x00df, 0x00c9,
		[0x24] = 0x00a4, [0x40] = 0x00a1, [0x5b] = 0x00c4, [0x5c] = 0x00d6,
		[0x5d] = 0x00d1, [0x5e] = 0x00dc, [0x5f] = 0x00a7, [0x60] = 0x00bf,
		[0x7b] = 0x00e4, [0x7c] = 0x00f6, [0x7d] = 0x00f1, [0x7e] = 0x00fc, [0x7f] = 0x00e0,
	};
	static const uint16_t extension[128] = {
		[0x14] = '^', [0x28] = '{', [0x29] = '}', [0x2f] = '\\', [0x3c] = '[', [0x3d] = '~',
		[0x3e] = ']', [0x40] = '|', [0x65] = 0x20ac,
	};
	size_t ascii = 0, used = 0;
	bool escape = false;

	/* Current PLMN provides a byte count and no encoding tag. */
	while (ascii < length && bytes[ascii] >= 0x20 && bytes[ascii] <= 0x7e) {
		ascii++;
	}
	size_t end = ascii;
	while (end < length && bytes[end] == 0) {
		end++;
	}
	if (end == length) {
		used = ascii < capacity ? ascii : capacity - 1;
		memcpy(name, bytes, used);
		name[used] = 0;
		return;
	}
	size_t spare = length * 8 % 7;
	if (spare != 0 && bytes[length - 1] >> (8 - spare) != 0) {
		name[0] = 0;
		return;
	}
	for (size_t bit = 0; bit + 7 <= length * 8; bit += 7) {
		size_t octet = bit / 8;
		unsigned shift = bit % 8;
		unsigned value = bytes[octet] >> shift;

		if (shift > 1) {
			value |= (unsigned)bytes[octet + 1] << (8 - shift);
		}
		value &= 0x7f;
		/* Seven spare bits can look like a final '@' or carriage return. */
		if (!escape && bit + 7 == length * 8 && (value == 0 || value == 0x0d)) {
			break;
		}
		if (!escape && value == 0x1b) {
			escape = true;
			continue;
		}
		uint16_t c = escape ? extension[value] : (alphabet[value] ? alphabet[value] : (uint16_t)value);
		escape = false;
		if (c < 0x20) {
			used = 0;
			break;
		}
		size_t width = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
		if (width >= capacity - used) {
			break;
		}
		if (width == 3) {
			name[used++] = (char)(0xe0 | c >> 12);
			name[used++] = (char)(0x80 | ((c >> 6) & 0x3f));
		} else if (width == 2) {
			name[used++] = (char)(0xc0 | c >> 6);
		}
		name[used++] = (char)(width == 1 ? c : 0x80 | (c & 0x3f));
	}
	name[escape ? 0 : used] = 0;
}

int
hakios_nas_apply(struct hakios_nas_state *state, const void *frame, size_t length)
{
	const uint8_t *data = frame;
	struct hakios_nas_state next;
	uint16_t message, payload_size;
	size_t at;
	bool serving = false, signal = false, success = false, result_seen = false;
	int16_t level = 0;
	uint8_t radio = 0;

	if (state == NULL || data == NULL || length < 7) return -1;
	if (data[0] != 2 && data[0] != 4) return 0;
	message = le16(data + 3);
	if (message != 0x24 && message != 0x4f && message != 0x51) return 0;
	if ((message == 0x4f && data[0] != 2) || (message == 0x51 && data[0] != 4)) return 0;
	payload_size = le16(data + 5);
	if ((size_t)payload_size != length - 7) return -1;
	next = *state;
	for (at = 7; at < length;) {
		uint8_t type;
		uint16_t size;
		const uint8_t *value;
		if (length - at < 3) return -1;
		type = data[at];
		size = le16(data + at + 1);
		at += 3;
		if (size > length - at) return -1;
		value = data + at;
		at += size;
		if (type == 2 && data[0] == 2) {
			if (size != 4) return -1;
			result_seen = true;
			success = le16(value) == 0;
		} else if (message == 0x24 && type == 1) {
			static unsigned shown;

			if (size < 5 || size < (size_t)5 + value[4]) return -1;
			if (shown++ < 4) {
				printf("nas: serving system: registration %u (0 none, 1 registered, 2 searching, 3 denied, 4 unknown), "
				    "CS %u, PS %u, network %u, %u radios%s%u\n", value[0], value[1], value[2], value[3], value[4],
				    value[4] ? ", the first " : "", value[4] ? value[5] : 0);
			}
			/*
			 * The modem answers the serving system and the signal strength in separate messages, and
			 * on this phone the two alternate ("registered, no reading" / "not registered, -86 dBm",
			 * cycles 39 to 41). The last reading is kept across a "not registered" sample, so that
			 * the bars come back with the registration instead of waiting for the next reading:
			 * bars only while registered, from the last reading there is.
			 */
			next.registered = value[0] == 1;
			next.packet_attached = value[2] == 1;
			next.bars = next.registered && next.has_signal ? bars_for(next.dbm) : 0;
			serving = true;
		} else if (message == 0x24 && type == 0x12 && size >= 5 && size >= (size_t)5 + value[4]) {
			next.mcc = le16(value);
			next.mnc = le16(value + 2);
			nas_operator_name(next.operator_name, sizeof(next.operator_name), value + 5, value[4]);
			serving = true;
		} else if (message == 0x24 && type == 0x1a && size >= 1) {
			next.has_tz = true;
			next.tz_quarters = (int8_t)value[0];
		} else if (message == 0x24 && type == 0x1b && size >= 1) {
			next.dst_hours = value[0];
		} else if ((message == 0x4f || message == 0x51) && type == 0x17 && size >= 4) {
			level = (int16_t)le16(value); radio = 12; signal = true;
		} else if ((message == 0x4f || message == 0x51) && type == 0x14 && size >= 6 && radio != 12) {
			level = (int16_t)le16(value + 2); radio = 8; signal = true;
		} else if ((message == 0x4f || message == 0x51) && type == 0x13 && size >= 3 && !signal) {
			level = (int8_t)value[0]; radio = 5; signal = true;
		} else if ((message == 0x4f || message == 0x51) && type == 0x12 && size >= 1 && !signal) {
			level = (int8_t)value[0]; radio = 4; signal = true;
		}
	}
	if (data[0] == 2 && (!result_seen || !success)) return 0;
	if (signal && level >= -150 && level <= -30) {
		next.has_signal = true;
		next.dbm = level;
		next.radio_interface = radio;
		next.bars = next.registered ? bars_for(level) : 0;
	}
	if (!serving && !signal) return 0;
	if (next.registered == state->registered && next.packet_attached == state->packet_attached &&
	    next.has_signal == state->has_signal && next.mcc == state->mcc && next.mnc == state->mnc &&
	    strcmp(next.operator_name, state->operator_name) == 0 && next.has_tz == state->has_tz &&
	    next.tz_quarters == state->tz_quarters && next.dst_hours == state->dst_hours &&
	    next.radio_interface == state->radio_interface && next.dbm == state->dbm && next.bars == state->bars) return 0;
	*state = next;
	return 1;
}

static void
nas_receive(void *context, uint32_t node, uint32_t port, const void *data, size_t length)
{
	struct hakios_nas_client *client = context;

	if (!client->connected || node != client->peer_node || port != client->peer_port) return;
	client->answers++;
	if (hakios_nas_apply(&client->state, data, length) == 1 && client->changed != NULL)
		client->changed(client->context, &client->state);
}

static void
nas_server(void *context, bool arrived, uint32_t service, uint32_t version, uint32_t instance,
    uint32_t node, uint32_t port)
{
	struct hakios_nas_client *client = context;
	(void)version;
	(void)instance;
	if (service != 3) return; /* QMI NAS */
	if (arrived && !client->connected) {
		client->connected = true;
		client->peer_node = node;
		client->peer_port = port;
		if (client->port != NULL) (void)hakios_nas_client_poll(client);
	} else if (!arrived && client->connected && node == client->peer_node && port == client->peer_port) {
		client->connected = false;
		client->state = (struct hakios_nas_state){0};
		if (client->changed != NULL) client->changed(client->context, &client->state);
	}
}

int
hakios_nas_client_open(struct hakios_nas_client *client, const struct hakios_qrtr_ops *transport,
    void (*changed)(void *, const struct hakios_nas_state *), void *context)
{
	int error;
	if (client == NULL || transport == NULL || transport->open == NULL || transport->lookup == NULL ||
	    transport->send == NULL || transport->close == NULL) return -1;
	*client = (struct hakios_nas_client){0};
	client->transport = transport;
	client->changed = changed;
	client->context = context;
	client->port = transport->open(nas_receive, nas_server, client);
	if (client->port == NULL) return -1;
	error = transport->lookup(client->port, 3, 0, 0);
	if (error != 0) {
		hakios_nas_client_close(client);
		return error;
	}
	return 0;
}

static int
nas_send(struct hakios_nas_client *client, uint8_t *request, size_t length)
{
	if (client == NULL || client->port == NULL || !client->connected) return -1;
	uint16_t transaction = __atomic_add_fetch(&client->transaction, 1, __ATOMIC_RELAXED);
	if (transaction == 0) transaction = __atomic_add_fetch(&client->transaction, 1, __ATOMIC_RELAXED);
	request[1] = (uint8_t)transaction;
	request[2] = (uint8_t)(transaction >> 8);
	return client->transport->send(client->port, client->peer_node, client->peer_port, request, length);
}

int
hakios_nas_client_poll(struct hakios_nas_client *client)
{
	uint8_t request[7] = {0};
	const uint8_t messages[2] = {0x24, 0x4f};

	for (unsigned i = 0; i < 2; i++) {
		request[3] = messages[i];
		int error = nas_send(client, request, sizeof(request));
		if (error != 0) return error;
	}
	return 0;
}

int
hakios_nas_client_register(struct hakios_nas_client *client)
{
	uint8_t request[] = { 0, 0, 0, 0x22, 0, 4, 0, 1, 1, 0, 1 }; /* automatic registration */

	return nas_send(client, request, sizeof(request));
}

void
hakios_nas_client_close(struct hakios_nas_client *client)
{
	if (client != NULL && client->port != NULL) {
		client->transport->close(client->port);
		client->port = NULL;
		client->connected = false;
	}
}
