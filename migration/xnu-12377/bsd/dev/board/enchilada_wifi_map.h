/* Enchilada WCN3990: ranges confirmed against the OxygenOS 11 device tree. */
#ifndef HAKIOS_ENCHILADA_WIFI_MAP_H
#define HAKIOS_ENCHILADA_WIFI_MAP_H

#include <stdbool.h>
#include <stdint.h>

static inline bool
enchilada_wifi_in_range(uint64_t physical, uint64_t size, uint64_t base, uint64_t length)
{
	return size != 0 && physical >= base && physical - base < length &&
	       size <= length - (physical - base);
}

static inline bool
enchilada_wifi_map_allowed(uint64_t physical, uint64_t size)
{
	/* Register window, and the WCN3990's reserved MSA crash-dump region. */
	return enchilada_wifi_in_range(physical, size, UINT64_C(0x18800000), UINT64_C(0x800000)) ||
	       enchilada_wifi_in_range(physical, size, UINT64_C(0x8df00000), UINT64_C(0x100000));
}
#endif
