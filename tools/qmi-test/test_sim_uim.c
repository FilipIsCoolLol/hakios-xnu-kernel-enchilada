/* Host regression test for the Enchilada UIM wire decoder. */
#include "sim_uim.h"
#include <assert.h>
#include <string.h>

int
main(void)
{
	struct hakios_sim_status status = { 0 };
	const uint16_t transaction = 0x1234;

	/* No provisioning indices are set. Slot 1 is empty and slot 2 has a PIN-locked USIM. */
	uint8_t response[] = {
		2, 0x34, 0x12, 0x2f, 0, 47, 0,
		2, 4, 0, 0, 0, 0, 0,
		0x10, 37, 0,
		0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 2,
		0, 0, 0, 0, 0, 0,
		1, 0, 0, 0, 0, 1,
		2, 2, 0, 0, 0, 0, 2, 0xa0, 0x00, 0, 1, 3, 10, 0, 0, 0,
	};
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_UNKNOWN);
	assert(hakios_uim_status_reply(response, sizeof(response), transaction, &status));
	assert(status.slot_count == 2);
	assert(status.slot[0] == HAKIOS_SIM_ABSENT);
	assert(status.slot[1] == HAKIOS_SIM_LOCKED);
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_LOCKED);
	uint8_t provision[HAKIOS_UIM_PRIMARY_REQUEST_SIZE];
	assert(hakios_uim_primary_request(provision, transaction, &status) == 0);
	response[39] = 1;
	response[48] = 0;
	assert(hakios_uim_status_reply(response, sizeof(response), transaction, &status));
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_PRESENT && !status.primary_ready);
	const uint8_t expected[] = { 0, 0x34, 0x12, 0x38, 0, 12, 0, 1, 2, 0, 0, 1, 0x10, 4, 0, 2, 2, 0xa0, 0 };
	assert(hakios_uim_primary_request(provision, transaction, &status) == sizeof(expected));
	assert(memcmp(provision, expected, sizeof(expected)) == 0);

	response[26] = 1; /* Two present cards. SIM preference belongs to the user. */
	assert(hakios_uim_status_reply(response, sizeof(response), transaction, &status));
	assert(hakios_uim_primary_request(provision, transaction, &status) == 0);
	response[26] = 0;
	response[17] = 0;
	response[18] = 1; /* Application 0 in slot 2 is already selected. */
	assert(hakios_uim_status_reply(response, sizeof(response), transaction, &status));
	assert(hakios_uim_primary_request(provision, transaction, &status) == 0);
	assert(!status.primary_ready);

	response[39] = 7;
	response[48] = 2;
	assert(hakios_uim_status_reply(response, sizeof(response), transaction, &status));
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_READY && status.primary_ready);

	/* Neither an old answer, a rejected operation, nor a malformed second slot replaces the snapshot. */
	assert(!hakios_uim_status_reply(response, sizeof(response), transaction + 1, &status));
	response[10] = 1;
	assert(!hakios_uim_status_reply(response, sizeof(response), transaction, &status));
	response[10] = 0;
	response[44] = 40;
	assert(!hakios_uim_status_reply(response, sizeof(response), transaction, &status));
	response[44] = 2;
	for (size_t length = 0; length < sizeof(response); length++) {
		assert(!hakios_uim_status_reply(response, length, transaction, &status));
		if (length >= 17) {
			/* Also make the QMI and TLV lengths consistent with the shorter buffer. */
			uint8_t short_response[sizeof(response)];
			memcpy(short_response, response, length);
			short_response[5] = (uint8_t)(length - 7);
			short_response[15] = (uint8_t)(length - 17);
			assert(!hakios_uim_status_reply(short_response, length, transaction, &status));
		}
	}
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_READY);

	/* Removal is an explicit absent-slot report. Zero reported slots remain unknown. */
	uint8_t removed[] = {
		2, 0x34, 0x12, 0x2f, 0, 31, 0,
		2, 4, 0, 0, 0, 0, 0,
		0x10, 21, 0,
		0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 2,
		0, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 0, 0,
	};
	assert(hakios_uim_status_reply(removed, sizeof(removed), transaction, &status));
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_ABSENT);
	removed[32] = 2;
	assert(hakios_uim_status_reply(removed, sizeof(removed), transaction, &status));
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_ERROR);
	removed[32] = 1;
	assert(hakios_uim_status_reply(removed, sizeof(removed), transaction, &status));
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_PRESENT);
	removed[32] = 0xff;
	assert(hakios_uim_status_reply(removed, sizeof(removed), transaction, &status));
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_UNKNOWN);
	removed[5] = 19;
	removed[15] = 9;
	removed[25] = 0;
	assert(hakios_uim_status_reply(removed, 26, transaction, &status));
	assert(hakios_sim_summary(&status) == HAKIOS_SIM_UNKNOWN);
}
