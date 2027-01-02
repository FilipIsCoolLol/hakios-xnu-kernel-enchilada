#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/board/nas.h>
#include "lte_qmi.h"

static void
test_settings(void)
{
	uint8_t response[] = {
		2, 0x34, 0x12, 0x2d, 0, 46, 0,
		2, 4, 0, 0, 0, 0, 0,
		0x1e, 4, 0, 13, 12, 11, 10,
		0x20, 4, 0, 1, 12, 11, 10,
		0x21, 4, 0, 0, 255, 255, 255,
		0x15, 4, 0, 1, 1, 1, 1,
		0x29, 4, 0, 0x00, 0x08, 0, 0,
		0x2b, 1, 0, 4,
	};
	struct lte_ipv4_settings ip = { 0 };

	assert(lte_qmi_ipv4(response, sizeof(response), 0x1234, &ip));
	assert(ip.address == 0x0a0b0c0d && ip.gateway == 0x0a0b0c01);
	assert(ip.mask == 0xffffff00 && ip.dns1 == 0x01010101 && ip.dns2 == 0 && ip.mtu == 1500);
	assert(!lte_qmi_ipv4(response, sizeof(response), 0x1235, &ip));
	assert(ip.address == 0x0a0b0c0d);
	for (size_t size = 0; size < sizeof(response); size++) {
		assert(!lte_qmi_ipv4(response, size, 0x1234, &ip));
	}
	response[sizeof(response) - 1] = 6;
	assert(!lte_qmi_ipv4(response, sizeof(response), 0x1234, &ip));
	response[sizeof(response) - 1] = 4;
	response[10] = 1;
	response[12] = 70;
	uint16_t error = 0;
	assert(!lte_qmi_reply(response, sizeof(response), 0x1234, 0x2d, &error) && error == 70);
	assert(!lte_qmi_ipv4(response, sizeof(response), 0x1234, &ip));
	response[10] = response[12] = 0;
	response[21] = 0x1e;
	assert(!lte_qmi_ipv4(response, sizeof(response), 0x1234, &ip)); /* duplicate address */
	response[21] = 0x20;
	response[sizeof(response) - 3] = 2;
	assert(!lte_qmi_ipv4(response, sizeof(response), 0x1234, &ip)); /* truncated final TLV */
}

static void
test_nas_attachment(void)
{
	uint8_t serving[] = { 4, 0, 0, 0x24, 0, 9, 0, 1, 6, 0, 1, 1, 2, 2, 1, 8 };
	struct hakios_nas_state nas = { 0 };

	assert(hakios_nas_apply(&nas, serving, sizeof(serving)) == 1);
	assert(nas.registered && !nas.packet_attached);
	serving[12] = 1;
	assert(hakios_nas_apply(&nas, serving, sizeof(serving)) == 1);
	assert(nas.registered && nas.packet_attached);
	assert(hakios_nas_apply(&nas, serving, sizeof(serving)) == 0);
	serving[12] = 2;
	assert(hakios_nas_apply(&nas, serving, sizeof(serving)) == 1);
	assert(nas.registered && !nas.packet_attached);
}

static void
test_nas_operator_name(void)
{
	uint8_t report[] = {
		4, 0, 0, 0x24, 0, 23, 0,
		1, 5, 0, 1, 1, 1, 2, 0,
		0x12, 12, 0, 226, 0, 5, 0, 7, 0xc4, 0xe4, 0x31, 0x09, 0x92, 0x3e, 0x01,
	};
	struct hakios_nas_state nas = { 0 };
	uint8_t *name = report + sizeof(report) - 7;
	const uint8_t extended[] = { 0xd4, 0x02, 0x1b, 0xb4, 0x29, 0x87, 0 };

	assert(hakios_nas_apply(&nas, report, sizeof(report)) == 1);
	assert(nas.registered && nas.packet_attached && strcmp(nas.operator_name, "DIGI RO") == 0);
	memcpy(name, "TestNet", 7);
	assert(hakios_nas_apply(&nas, report, sizeof(report)) == 1);
	assert(strcmp(nas.operator_name, "TestNet") == 0);
	memcpy(name, extended, sizeof(extended));
	assert(hakios_nas_apply(&nas, report, sizeof(report)) == 1);
	assert(strcmp(nas.operator_name, "Tél €!") == 0);
	assert(hakios_nas_apply(&nas, report, sizeof(report) - 1) == -1);
	assert(strcmp(nas.operator_name, "Tél €!") == 0);

	/* Firmware can send the description separately after the registered report. */
	uint8_t name_only[] = { 4, 0, 0, 0x24, 0, 12, 0, 0x12, 9, 0, 226, 0, 5, 0, 4, 'D', 'I', 'G', 'I' };
	assert(hakios_nas_apply(&nas, name_only, sizeof(name_only)) == 1);
	assert(nas.registered && nas.packet_attached && strcmp(nas.operator_name, "DIGI") == 0);
}

int
main(void)
{
	test_settings();
	test_nas_attachment();
	test_nas_operator_name();
	puts("LTE QMI settings, NAS attachment and carrier name checks passed");
	return 0;
}
