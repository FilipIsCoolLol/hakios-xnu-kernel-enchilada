/* SDM845 SLIMbus QMI framing. Protocol constants: Linux v6.12 qcom-ngd-ctrl.c. */
#ifndef HAKIOS_MIC845_QMI_H
#define HAKIOS_MIC845_QMI_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline uint16_t mic845_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

/* One mandatory u32 TLV and one optional u32 TLV, with a QMI service header. */
static inline void mic845_qmi_request(uint8_t out[21], uint16_t transaction,
    uint16_t message, uint32_t value, uint32_t option)
{
	out[0] = 0;
	out[1] = (uint8_t)transaction; out[2] = (uint8_t)(transaction >> 8);
	out[3] = (uint8_t)message; out[4] = (uint8_t)(message >> 8);
	out[5] = 14; out[6] = 0;
	out[7] = 1; out[8] = 4; out[9] = 0;
	out[14] = 0x10; out[15] = 4; out[16] = 0;
	for (unsigned n = 0; n < 4; n++) {
		out[10 + n] = (uint8_t)(value >> (n * 8));
		out[17 + n] = (uint8_t)(option >> (n * 8));
	}
}

/* Reject unrelated, truncated, duplicate-result or malformed replies. */
static inline bool mic845_qmi_result(const uint8_t *p, size_t length,
    uint16_t transaction, uint16_t message, uint16_t *result, uint16_t *error)
{
	if (length < 7 || p[0] != 2 || mic845_le16(p + 1) != transaction ||
	    mic845_le16(p + 3) != message || mic845_le16(p + 5) != length - 7) return false;
	bool found = false;
	uint16_t r = 0, e = 0;
	for (size_t at = 7; at < length;) {
		if (length - at < 3) return false;
		unsigned n = mic845_le16(p + at + 1);
		if (n > length - at - 3) return false;
		if (p[at] == 2) {
			if (found || n != 4) return false;
			r = mic845_le16(p + at + 3); e = mic845_le16(p + at + 5);
			found = true;
		}
		at += 3 + n;
	}
	if (found) { *result = r; *error = e; }
	return found;
}
#endif
