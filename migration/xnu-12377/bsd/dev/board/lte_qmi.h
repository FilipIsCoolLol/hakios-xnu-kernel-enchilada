#ifndef HAKIOS_LTE_QMI_H
#define HAKIOS_LTE_QMI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline uint16_t
lte_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t
lte_le32(const uint8_t *p)
{
	return (uint32_t)lte_le16(p) | (uint32_t)lte_le16(p + 2) << 16;
}

static inline bool
lte_qmi_header(const uint8_t *p, size_t length, uint8_t type)
{
	return length >= 7 && p[0] == type && lte_le16(p + 5) == length - 7;
}

/* Find a single field while validating the whole QRTR datagram. */
static inline const uint8_t *
lte_qmi_field(const uint8_t *p, size_t length, uint8_t type, uint16_t *size)
{
	const uint8_t *value = NULL;

	if (length < 7) {
		return NULL;
	}
	for (size_t at = 7; at != length;) {
		if (length - at < 3) {
			return NULL;
		}
		uint8_t tag = p[at];
		uint16_t n = lte_le16(p + at + 1);
		at += 3;
		if (n > length - at) {
			return NULL;
		}
		if (tag == type) {
			if (value != NULL) {
				return NULL;
			}
			value = p + at;
			*size = n;
		}
		at += n;
	}
	return value;
}

static inline bool
lte_qmi_reply(const uint8_t *p, size_t length, uint16_t txn, uint16_t message, uint16_t *error)
{
	uint16_t size;

	if (!lte_qmi_header(p, length, 2) || lte_le16(p + 1) != txn || lte_le16(p + 3) != message) {
		return false;
	}
	const uint8_t *result = lte_qmi_field(p, length, 2, &size);
	if (result == NULL || size != 4) {
		return false;
	}
	*error = lte_le16(result + 2);
	return lte_le16(result) == 0 && *error == 0;
}

static inline uint32_t
lte_qmi_get_u32(const uint8_t *p, size_t length, uint8_t type)
{
	uint16_t size;
	const uint8_t *v = lte_qmi_field(p, length, type, &size);

	return v != NULL && size == 4 ? lte_le32(v) : 0;
}

struct lte_ipv4_settings {
	uint32_t address, mask, gateway, dns1, dns2, mtu;
};

static inline bool
lte_qmi_ipv4(const uint8_t *p, size_t length, uint16_t txn, struct lte_ipv4_settings *settings)
{
	uint16_t error, size;

	if (!lte_qmi_reply(p, length, txn, 0x002d, &error)) {
		return false;
	}
	const uint8_t *family = lte_qmi_field(p, length, 0x2b, &size);
	if (family != NULL && (size != 1 || family[0] != 4)) {
		return false;
	}
	struct lte_ipv4_settings next = {
		.address = lte_qmi_get_u32(p, length, 0x1e),
		.mask = lte_qmi_get_u32(p, length, 0x21),
		.gateway = lte_qmi_get_u32(p, length, 0x20),
		.dns1 = lte_qmi_get_u32(p, length, 0x15),
		.dns2 = lte_qmi_get_u32(p, length, 0x16),
		.mtu = lte_qmi_get_u32(p, length, 0x29),
	};
	if (next.address >> 24 == 0 || next.address >> 24 >= 224 ||
	    (next.address >> 24) == 127 || (next.mtu != 0 && next.mtu < 576)) {
		return false;
	}
	if (next.mtu > 1500) {
		next.mtu = 1500;
	}
	*settings = next;
	return true;
}

#endif
