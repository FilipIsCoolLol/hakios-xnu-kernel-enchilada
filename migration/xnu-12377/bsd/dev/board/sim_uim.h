/* QMI UIM card status and primary 3GPP subscription selection. */
#ifndef _HAKIOS_SIM_UIM_H_
#define _HAKIOS_SIM_UIM_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HAKIOS_QMI_UIM_SERVICE 0x0b
#define HAKIOS_UIM_GET_CARD_STATUS 0x002f
#define HAKIOS_UIM_CHANGE_PROVISIONING_SESSION 0x0038
#define HAKIOS_SIM_SLOTS 2
#define HAKIOS_SIM_AID_MAX 32
#define HAKIOS_UIM_PRIMARY_REQUEST_SIZE (17 + HAKIOS_SIM_AID_MAX)

/* Ordered for the summary of a dual-SIM tray. */
enum hakios_sim_state {
	HAKIOS_SIM_UNKNOWN,
	HAKIOS_SIM_ABSENT,
	HAKIOS_SIM_ERROR,
	HAKIOS_SIM_PRESENT,
	HAKIOS_SIM_LOCKED,
	HAKIOS_SIM_READY,
};

struct hakios_sim_status {
	enum hakios_sim_state slot[HAKIOS_SIM_SLOTS];
	uint8_t slot_count;
	bool primary_ready;
	uint8_t provision_slot, aid_length, aid[HAKIOS_SIM_AID_MAX];
};

static inline uint16_t
hakios_uim_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline bool
hakios_uim_cards(const uint8_t *p, size_t length, struct hakios_sim_status *status)
{
	/* Four provisioning indices precede the slot array. They can all be unset with a SIM inserted. */
	if (length < 9 || p[8] > HAKIOS_SIM_SLOTS) {
		return false;
	}
	unsigned slots = p[8], present = 0;
	uint16_t primary = hakios_uim_le16(p);
	uint8_t candidate_type = 0;
	size_t at = 9;
	struct hakios_sim_status next = { .slot_count = (uint8_t)slots };

	for (unsigned slot = 0; slot < slots; slot++) {
		if (length - at < 6) {
			return false;
		}
		uint8_t card = p[at], apps = p[at + 5];
		uint8_t upin = p[at + 1];
		enum hakios_sim_state state = HAKIOS_SIM_UNKNOWN;

		switch (card) {
		case 0: state = HAKIOS_SIM_ABSENT; break;
		case 1: state = HAKIOS_SIM_PRESENT; present++; break;
		case 2: state = HAKIOS_SIM_ERROR; break;
		}
		at += 6;
		for (unsigned i = 0; i < apps; i++) {
			if (length - at < 14 || p[at + 6] > length - at - 14) {
				return false;
			}
			uint8_t type = p[at], app_state = p[at + 1], aid_length = p[at + 6];
			if (card == 1 && (type == 1 || type == 2)) {
				const uint8_t *pin = p + at + 7 + aid_length;
				uint8_t effective_pin = pin[0] != 0 ? upin : pin[1];
				bool locked = (app_state >= 2 && app_state <= 5) || effective_pin == 1 ||
				    effective_pin == 4 || effective_pin == 5;

				if (app_state == 7 && !locked) {
					state = HAKIOS_SIM_READY;
					next.primary_ready |= primary == (slot << 8 | i);
				} else if (locked && state < HAKIOS_SIM_LOCKED) {
					state = HAKIOS_SIM_LOCKED;
				}
				if (primary == UINT16_MAX && !locked && (app_state == 1 || app_state == 7) &&
				    type > candidate_type && aid_length > 0 && aid_length <= HAKIOS_SIM_AID_MAX) {
					candidate_type = type;
					next.provision_slot = (uint8_t)(slot + 1);
					next.aid_length = aid_length;
					for (unsigned n = 0; n < aid_length; n++) {
						next.aid[n] = p[at + 7 + n];
					}
				}
			}
			at += 14 + aid_length;
		}
		next.slot[slot] = state;
	}
	if (at != length) {
		return false;
	}
	/* An existing subscription or a choice between two cards belongs to the user. */
	if (present != 1 || (next.provision_slot != 0 && next.slot[next.provision_slot - 1] == HAKIOS_SIM_LOCKED)) {
		next.provision_slot = next.aid_length = 0;
	}
	*status = next;
	return true;
}

static inline bool
hakios_uim_status_reply(const uint8_t *p, size_t length, uint16_t transaction, struct hakios_sim_status *status)
{
	if (length < 7 || p[0] != 2 || hakios_uim_le16(p + 1) != transaction ||
	    hakios_uim_le16(p + 3) != HAKIOS_UIM_GET_CARD_STATUS || hakios_uim_le16(p + 5) != length - 7) {
		return false;
	}
	bool success = false, have_cards = false;
	struct hakios_sim_status next;

	for (size_t at = 7; at != length;) {
		if (length - at < 3) {
			return false;
		}
		uint8_t tag = p[at];
		size_t size = hakios_uim_le16(p + at + 1);
		at += 3;
		if (size > length - at) {
			return false;
		}
		if (tag == 2) {
			if (success || size != 4 || hakios_uim_le16(p + at) != 0 || hakios_uim_le16(p + at + 2) != 0) {
				return false;
			}
			success = true;
		} else if (tag == 0x10) {
			if (have_cards || !hakios_uim_cards(p + at, size, &next)) {
				return false;
			}
			have_cards = true;
		}
		at += size;
	}
	if (!success || !have_cards) {
		return false;
	}
	*status = next;
	return true;
}

static inline size_t
hakios_uim_primary_request(uint8_t request[HAKIOS_UIM_PRIMARY_REQUEST_SIZE], uint16_t transaction,
    const struct hakios_sim_status *status)
{
	if (transaction == 0 || status->provision_slot == 0 || status->provision_slot > HAKIOS_SIM_SLOTS ||
	    status->aid_length == 0 || status->aid_length > HAKIOS_SIM_AID_MAX) {
		return 0;
	}
	const uint8_t prefix[] = { 0, (uint8_t)transaction, (uint8_t)(transaction >> 8), HAKIOS_UIM_CHANGE_PROVISIONING_SESSION, 0,
		(uint8_t)(10 + status->aid_length), 0,
		1, 2, 0, 0, 1, /* activate the primary 3GPP session */
		0x10, (uint8_t)(2 + status->aid_length), 0, status->provision_slot, status->aid_length };

	for (size_t n = 0; n < sizeof(prefix); n++) {
		request[n] = prefix[n];
	}
	for (unsigned n = 0; n < status->aid_length; n++) {
		request[sizeof(prefix) + n] = status->aid[n];
	}
	return sizeof(prefix) + status->aid_length;
}

static inline enum hakios_sim_state
hakios_sim_summary(const struct hakios_sim_status *status)
{
	enum hakios_sim_state first = status->slot[0], second = status->slot[1];
	enum hakios_sim_state summary = first > second ? first : second;
	if (summary == HAKIOS_SIM_ABSENT && (first == HAKIOS_SIM_UNKNOWN ||
	    (status->slot_count == HAKIOS_SIM_SLOTS && second == HAKIOS_SIM_UNKNOWN))) {
		return HAKIOS_SIM_UNKNOWN;
	}
	return summary;
}

#endif
