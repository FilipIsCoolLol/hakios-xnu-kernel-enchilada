#ifndef HAKIOS_HID_MOTION_FEED_H
#define HAKIOS_HID_MOTION_FEED_H

#include <stdbool.h>
#include <stdint.h>

#define MOTION_VERSION 3
#define MOTION_ACCEL 0
#define MOTION_GYRO 1
#define MOTION_COMPASS 2
#define MOTION_MAGNETIC_ROTATION 7
#define MOTION_MAG_CALIBRATION 9
#define MOTION_SENSOR_COUNT 7
#define MOTION_RING_SIZE 32

/* ABI of kern.hakios.motion in XNU sys/board/motion.h. */
struct hakios_motion_x {
	uint32_t version, streaming, found;
	uint32_t rate[MOTION_SENSOR_COUNT];
	struct {
		uint64_t time, hub_time;
		uint32_t v[3];
		int32_t accuracy;
		uint32_t count;
	} sample[MOTION_SENSOR_COUNT];
};

/* ABI of kern.hakios.motion_ring in XNU sys/board/motion.h. */
struct motion_reading {
	uint64_t time;
	uint32_t v[3];
	int32_t accuracy;
};

struct motion_ring {
	uint32_t version;
	uint32_t count[MOTION_SENSOR_COUNT];
	struct motion_reading sample[MOTION_SENSOR_COUNT][MOTION_RING_SIZE];
};

struct motion_feed {
	bool started;
	uint32_t seen;
	uint64_t sent;
	uint64_t due;
	long long interval;
};

static inline unsigned
motion_pending(const struct motion_feed *feed, uint32_t newest)
{
	uint32_t pending = feed->started ? newest - feed->seen : 1;
	return pending > MOTION_RING_SIZE ? MOTION_RING_SIZE : pending;
}

static inline bool
motion_feed_take(struct motion_feed *feed, uint64_t time, long long interval, uint64_t period)
{
	if (time <= feed->sent || interval == 0) {
		return false;
	}
	if (interval != feed->interval) {
		feed->due = 0;
		feed->interval = interval;
	}
	if (interval > 0) {
		uint64_t step = (uint64_t)interval;
		uint64_t earliest = time + period / 2;

		if (earliest < feed->due) {
			return false;
		}
		if (feed->due == 0) {
			feed->due = time + step;
		} else {
			/* Keep the requested phase across quantized or late samples. */
			feed->due += (1 + (earliest - feed->due) / step) * step;
		}
	}
	feed->sent = time;
	return true;
}

#endif
