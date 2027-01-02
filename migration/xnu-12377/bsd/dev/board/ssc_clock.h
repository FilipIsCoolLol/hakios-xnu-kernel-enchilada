#ifndef HAKIOS_SSC_CLOCK_H
#define HAKIOS_SSC_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

struct ssc_clock {
	bool ready;
	int64_t offset;
};

static inline uint64_t
ssc_sample_time(struct ssc_clock *clock, uint64_t hub, uint64_t received, uint64_t previous)
{
	if (hub > INT64_MAX || received > INT64_MAX) {
		return received;
	}
	int64_t offset = (int64_t)received - (int64_t)hub;

	/* Least-delayed packet anchors all three sensors to the same clock. */
	if (!clock->ready || offset < clock->offset) {
		clock->offset = offset;
		clock->ready = true;
	}
	int64_t measured = (int64_t)hub + clock->offset;
	uint64_t time = measured > 0 ? (uint64_t)measured : 0;
	if (time > previous) {
		return time;
	}
	return previous < received ? previous + 1 : received;
}

#endif
