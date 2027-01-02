/* Publish the SSC accelerometer, gyro and compass as built-in iOS HID services. */
#ifndef HAKIOS_HID_MOTION_H
#define HAKIOS_HID_MOTION_H

#include "hid_motion_feed.h"

#define MOTION_POLL_US 20000
#define MOTION_NOT_CONFIGURED 0xffffffffLL

typedef IOHIDEventRef (*motion_event_fn)(CFAllocatorRef, uint64_t, double, double, double, uint32_t);

static struct motion_sensor {
	const char *product;
	const char *event;
	unsigned index;
	unsigned usage;
	double scale;
	IOHIDEventSystemClientRef client;
} motion_sensors[] = {
	{ "HakiOS accelerometer", "IOHIDEventCreateAccelerometerEvent", MOTION_ACCEL, 0x03, -1.0 / 9.80665, NULL },
	{ "HakiOS gyroscope", "IOHIDEventCreateGyroEvent", MOTION_GYRO, 0x09, 1.0, NULL },
	{ "HakiOS compass", "IOHIDEventCreateCompassEvent", MOTION_COMPASS, 0x0a, 1.0, NULL },
};

static void *
motion_thread(void *argument)
{
	const struct motion_sensor *sensor = argument;
	unsigned index = sensor->index;
	struct motion_feed feed = { 0 };
	struct hakios_motion_x latest;
	struct service *settings = NULL;
	motion_event_fn create = (motion_event_fn)dlsym(RTLD_DEFAULT, sensor->event);
	uint64_t period = MOTION_POLL_US;
	bool ready = false, delivered = false;

	if (create == NULL) {
		say("hakios: %s: missing %s\n", sensor->product, sensor->event);
		return NULL;
	}
	pthread_setname_np(sensor->product);
	for (unsigned waited = 0; waited < ORIENTATION_WAIT_S; ++waited) {
		if (motion_snapshot(&latest) && motion_sensor_here(&latest, index)) {
			double rate = motion_float(latest.rate[index]);
			if (rate >= 1 && rate <= 1000) {
				period = (uint64_t)(1000000.0 / rate);
			}
			ready = true;
			break;
		}
		sleep(1);
	}
	if (!ready) {
		say("hakios: %s: the sensor hub did not deliver samples\n", sensor->product);
		return NULL;
	}
	IOHIDServiceClientRef service = make_service_kept(sensor->client, sensor->product, 0xff00, sensor->usage, false,
	    &settings);
	if (service == NULL) {
		return NULL;
	}

	for (;;) {
		struct motion_ring ring;
		size_t size = sizeof(ring);
		long long interval = settings->report_interval;
		if (interval == 0) {
			feed.started = false;
			feed.due = 0;
		} else if (sysctlbyname("kern.hakios.motion_ring", &ring, &size, NULL, 0) == 0 &&
		    size == sizeof(ring) && ring.version == MOTION_VERSION) {
			uint32_t newest = ring.count[index];
			unsigned pending = motion_pending(&feed, newest);
			for (; pending != 0; --pending) {
				const struct motion_reading *sample = &ring.sample[index][(newest - pending) % MOTION_RING_SIZE];
				double x = motion_float(sample->v[0]);
				double y = motion_float(sample->v[1]);
				double z = motion_float(sample->v[2]);
				if (!isfinite(x) || !isfinite(y) || !isfinite(z) ||
				    !motion_feed_take(&feed, micros(sample->time),
				    interval >= MOTION_NOT_CONFIGURED ? -1 : interval, period)) {
					continue;
				}
				IOHIDEventRef event = create(NULL, sample->time, x * sensor->scale, y * sensor->scale,
				    z * sensor->scale, 0);
				if (event == NULL) {
					continue;
				}
				IOHIDEventSetIntegerValue(event, FIELD_IS_BUILT_IN, 1);
				IOHIDVirtualServiceClientDispatchEvent(service, event);
				CFRelease(event);
				if (!delivered) {
					say("hakios: %s: first HID sample dispatched (page ff00, usage %#x)\n",
					    sensor->product, sensor->usage);
					delivered = true;
				}
			}
			feed.seen = newest;
			feed.started = true;
		}
		usleep(MOTION_POLL_US);
	}
}

static void
motion_start(IOHIDEventSystemClientRef client)
{
	struct hakios_motion_x m;
	int wanted;
	size_t attitude_size = 0;
	int sensors = (1 << MOTION_ACCEL) | (1 << MOTION_GYRO) | (1 << MOTION_COMPASS);

	if (!motion_snapshot(&m)) {
		return;
	}
	if (sysctlbyname("kern.hakios.attitude", NULL, &attitude_size, NULL, 0) == 0 && attitude_size != 0) {
		sensors |= 1 << MOTION_MAGNETIC_ROTATION;
	}
	size_t calibration_size = 0;
	if (sysctlbyname("kern.hakios.mag_calibration", NULL, &calibration_size, NULL, 0) == 0 && calibration_size != 0) {
		sensors |= 1 << MOTION_MAG_CALIBRATION;
	}
	size_t size = sizeof(wanted);
	if (sysctlbyname("kern.hakios.sensors_wanted", &wanted, &size, NULL, 0) == 0 &&
	    size == sizeof(wanted) && (wanted & sensors) != sensors) {
		wanted |= sensors;
		if (sysctlbyname("kern.hakios.sensors_wanted", NULL, NULL, &wanted, sizeof(wanted)) != 0) {
			say("hakios: unable to request SSC motion streams: %s\n", strerror(errno));
		}
	}
	for (unsigned i = 0; i < sizeof(motion_sensors) / sizeof(motion_sensors[0]); ++i) {
		pthread_t thread;
		motion_sensors[i].client = client;
		if (pthread_create(&thread, NULL, motion_thread, &motion_sensors[i]) == 0) {
			pthread_detach(thread);
		}
	}
}

#endif
