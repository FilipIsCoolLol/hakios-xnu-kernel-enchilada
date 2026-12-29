/* OnePlus 6 PMI8998 SMB2 policy. Register layout: Linux qcom_smbx.c.
 * Hardware limits/JEITA remain in force; no float-voltage or thermal-threshold
 * writes.
 */
#ifndef ENCHILADA_SMB2_POLICY_H
#define ENCHILADA_SMB2_POLICY_H
#include <stdbool.h>
#include <stdint.h>
struct enchilada_smb2_io {
  void *ctx;
  bool (*read)(void *, uint16_t, uint8_t *);
  bool (*update)(void *, uint16_t, uint8_t, uint8_t);
};
enum {
  SMB2_POLICY_OFF = 0,
  SMB2_POLICY_ENABLED = 1,
  SMB2_POLICY_THERMAL = 2,
  SMB2_POLICY_FAULT = 3,
  SMB2_POLICY_IO = -1
};
/* If APSD stalls after attachment, request detection once after two
 * successive incomplete samples. Never change the current limit here. */
static inline bool smb2_retry_detection(unsigned *pending, int policy, int status) {
  if (policy == SMB2_POLICY_OFF) *pending = 0;
  if (policy != SMB2_POLICY_ENABLED || status < 0 || (status & 1)) {
    if (*pending == 1) *pending = 0;
    return false;
  }
  return *pending < 2 && ++*pending == 2;
}

static inline int smb2_enchilada_apply(struct enchilada_smb2_io *io,
                                       int temperature_mc, int voltage_mv,
                                       int *input_ma) {
  uint8_t plugin, apsd = 0, apsd_status = 0, status;
  *input_ma = 0;
  if (!io->read(io->ctx, 0x1310, &plugin) ||
      !io->read(io->ctx, 0x1007, &status))
    goto failed;
  if (!(plugin & 0x10))
    return io->update(io->ctx, 0x1042, 1, 0) ? SMB2_POLICY_OFF : SMB2_POLICY_IO;
  if (temperature_mc < 0 || temperature_mc >= 42000 || voltage_mv < 2500 ||
      voltage_mv > 4400) {
    return io->update(io->ctx, 0x1042, 1, 0) ? SMB2_POLICY_THERMAL
                                             : SMB2_POLICY_IO;
  }
  /* Hardware battery overvoltage, missing thermistor, and hard hot/cold
   * indications. */
  if (status & 0x73) {
    return io->update(io->ctx, 0x1042, 1, 0) ? SMB2_POLICY_FAULT
                                             : SMB2_POLICY_IO;
  }
  if (!io->read(io->ctx, 0x1307, &apsd_status) || !(apsd_status & 1) ||
      !io->read(io->ctx, 0x1308, &apsd))
    apsd = 0;
  /* Linux SMB2 classifies OCP as DCP. Ambiguous results stay at 500 mA.
   * Bit 7 is the ICL override latch, outside the APSD result mask. */
  *input_ma = ((apsd & 0x7f) == 0x02 || (apsd & 0x7f) == 0x04 ||
               (apsd & 0x7f) == 0x08) ? 1500 : 500;
  if (!io->update(io->ctx, 0x1061, 0xff,
                  40) || /* 1 A battery current, 25 mA/step */
      !io->update(io->ctx, 0x1370, 0xff, (uint8_t)(*input_ma / 25)) ||
      !io->update(io->ctx, 0x1366, 0x03,
                  0x02) || /* SDP default 500 mA; leave unrelated options */
      !io->update(io->ctx, 0x1090, 0x10,
                  0x10) || /* retain/enable hard JEITA limits */
      !io->update(io->ctx, 0x1051, 0xc0,
                  0) ||                     /* select software charge enable */
      !io->update(io->ctx, 0x1340, 1, 0) || /* resume USB input */
      !io->update(io->ctx, 0x1643, 1,
                  1) || /* pet existing watchdog, never disable it */
      !io->update(io->ctx, 0x1042, 1, 1))
    goto failed;
  return SMB2_POLICY_ENABLED;
failed:
  (void)io->update(io->ctx, 0x1042, 1, 0);
  return SMB2_POLICY_IO;
}
#endif
