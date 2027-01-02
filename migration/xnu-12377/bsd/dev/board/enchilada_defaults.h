/*
 * Enchilada subsystem boot switches: one short argument per subsystem, expanded
 * by the drivers themselves to their verified Enchilada defaults -- in the
 * kernel, not by a wrapper. Every driver whose gate reads one of these also
 * honours its own long-standing argument: an explicit long argument always
 * wins, and an explicit 0 (of either spelling) disables the subsystem even
 * when the short switch is 1. Unknown/typo values (anything but 0/1 for the
 * short switch) never enable anything.
 *
 *   enchilada_gpu=1        A630 backend (adreno B9A milestone), display backlight
 *                          defaults, fb_double + TE sync (see the framebuffer)
 *   enchilada_gpu_render=GL|MT
 *                          separate render choice for the GPU switch: GL is the
 *                          working Mesa EAGL path; MT is accepted and maps to
 *                          the existing metal=1 accelerator publication (the
 *                          Metal plugin itself is not finished -- see TESTING)
 *   enchilada_wifi=1       WCN3990/ath10k radio thread; wifi_station + wifi_irq
 *                          default on (as wifi=1's own stands_for table does on
 *                          the wcn6750 path). wifi_tkip_trial stays opt-in.
 *   enchilada_bluetooth=1  bt=4 (controller handed to bluetoothd) after the
 *                          verified 45 s; bt_mac still required for the address
 *                          iOS is given (or wifi_mac+1 / the NVM's, as before)
 *   enchilada_haptic=1     haptic=5 (Darwin's actuator service) at the strength
 *                          this phone was tuned to: haptic_strength defaults
 *                          to 70 under the short switch (55 without it)
 *   enchilada_audio=1      adsp8=217 steps with keep + ampkeep, as booted
 *   enchilada_touch=1      (the long-standing name) touch thread at the full
 *                          verified stage (steps default 4 under it); buttons
 *                          follow it as touchscreen= used to imply them
 *   enchilada_modem=1      modem=1 full bring-up, kept (the phone's modem/E911
 *                          path and the Wi-Fi radio's link dependency)
 *   enchilada_cpu=1        sdm845_cpufreq monitor + boost, thermal limiter
 *   cpueco=1               load scaling under the Enchilada thermal limiter
 *
 * Storage writes are never implied by any of these: ufs_write remains an
 * explicit argument only (enchilada_ufs_boot's historical write default is
 * deliberately not used by the minimal boot command; see TESTING.md).
 */
#ifndef HAKIOS_ENCHILADA_DEFAULTS_H
#define HAKIOS_ENCHILADA_DEFAULTS_H

#include <pexpert/pexpert.h>
#include <stdint.h>
#include <stdbool.h>

/* 1: enchilada_<name>=1 present. 0: absent, =0, or any other value. */
static inline bool
enchilada_switch_on(const char *name)
{
	uint32_t value = 0;

	return PE_parse_boot_argn(name, &value, sizeof(value)) && value == 1;
}

/* Was the long argument given at all (any value, including 0 = explicit off)? */
static inline bool
enchilada_arg_given(const char *name)
{
	uint32_t value = 0;

	return PE_parse_boot_argn(name, &value, sizeof(value));
}

#endif /* HAKIOS_ENCHILADA_DEFAULTS_H */
