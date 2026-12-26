/* Enchilada MAX98927 playback setup. Register/DAI references: Linux max98927.c
 * and Fuchsia max98927-registers.h. The caller implements reg16/data8 I2C and
 * verifies every write. Local sensing is enabled while playing; the PCM TX
 * pins remain high impedance. No receiver, microphone or PDM input.
 */
#ifndef HAKIOS_MAX98927_H
#define HAKIOS_MAX98927_H
#include <stdbool.h>
#include <stdint.h>

struct enchilada_max98927_io {
  void *ctx;
  bool (*write)(void *, uint16_t, uint8_t);
};

static inline void enchilada_max98927_off(struct enchilada_max98927_io *io) {
  /* Attempt every disable even if one transfer fails. */
  (void)io->write(io->ctx, 0x00ff, 0);
  (void)io->write(io->ctx, 0x003a, 0);
  (void)io->write(io->ctx, 0x003e, 0);
  (void)io->write(io->ctx, 0x0043, 0);
}

static inline bool enchilada_max98927_on(struct enchilada_max98927_io *io) {
  static const struct {
    uint16_t reg;
    uint8_t value;
  } config[] = {
      {0x00ff, 0},    {0x003a, 0},    {0x003e, 0},
      {0x0043, 0},    {0x001a, 0},
      {0x001b, 0},    {0x001c, 0xff}, {0x001d, 0xff},
      {0x001e, 0x01}, {0x001f, 0}, /* Enchilada slot map, TX remains off */
      {0x0035, 0},    {0x003b, 0}, /* PCM input, no PDM or tone generator */
      {0x0020, 0x40}, {0x0021, 0},    {0x0022, 0x22},
      {0x0023, 8},    {0x0024, 0x88}, /* 48 kHz, stereo I2S, 16 bits, 32
                                         BCLK/frame */
      /* Match the live Enchilada Android PCM mono source mapping. */
      {0x0018, 3},    {0x0019, 0},    {0x0025, 0x80},
      {0x0026, 0},    {0x0036, 0x20}, /* -8 dB digital attenuation */
      {0x003c, 1}, /* +3 dB analog gain; zero MUTES the speaker */
      {0x0037, 3}, /* Linux DC blocker/dither; keep volume ramping */
      {0x0039, 1}, /* DRE, matches Android and previous live state */
      /* Use the actual Enchilada ADC configuration, including both I/V
       * sense paths, without driving a feedback signal onto the bus. */
      {0x003f, 0xf7}, {0x0044, 0}, {0x0045, 0},
      {0x0046, 0},    {0x0047, 0}, {0x0048, 0},
      {0x0049, 0},    {0x004a, 0}, {0x004b, 0},
      /* Fixed conservative boost. Do not copy higher-power vendor values
       * or enable variable boost until its ceiling is verified. */
      {0x0086, 0},    {0x0040, 0}, {0x0042, 0},
      /* Mainline level-4 brownout attenuation. */
      {0x007f, 0x06}, {0x0082, 0x08},
      {0x0043, 0x07}, {0x003e, 0x03},
      {0x003a, 1},    {0x00ff, 1}  /* Enable last, after all setup is verified.
                                    */
  };
  for (unsigned i = 0; i < sizeof(config) / sizeof(config[0]); i++) {
    if (!io->write(io->ctx, config[i].reg, config[i].value)) {
      enchilada_max98927_off(io);
      return false;
    }
  }
  return true;
}
#endif
