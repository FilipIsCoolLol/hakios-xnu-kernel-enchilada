/* Supply calibrated magnetic headings to Compass when its native provider is silent. */
#import <CoreLocation/CoreLocation.h>
#import <Foundation/Foundation.h>
#import <UIKit/UIApplication.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include "compass_heading.h"
#include "hid_motion_feed.h"

/* ABI of kern.hakios.attitude in the migrated kernel. */
struct attitude_sample {
	uint64_t time;
	float quaternion[4];
	int32_t accuracy;
	uint32_t count;
};

struct compass_attitude {
	uint32_t version, found, streaming, reserved;
	struct attitude_sample sample[2];
};

/* Core Location 16.5's CLHeadingInternal value. Verify the initializer before installing hooks. */
struct client_heading {
	double x, y, z, magnetic, true_heading, accuracy, timestamp, temperature, magnitude, inclination;
	int calibration;
};

@interface CLHeading (HakiOSCompass)
- (instancetype)initWithClientHeading:(struct client_heading)reading;
@end

@interface CompassUpdates : NSObject
@property(nonatomic, strong) NSTimer *timer;
@property(nonatomic, strong) CLHeading *latest;
@property(nonatomic) uint64_t lastSample;
@property(nonatomic) BOOL delivered;
@property(nonatomic) BOOL reportedInterference;
@property(nonatomic) CFTimeInterval nextDiagnosis;
@end

@implementation CompassUpdates
- (void)dealloc
{
	[_timer invalidate];
}
@end

static char update_key;
/* Compass can recreate its location manager while calibration is in progress. */
static struct compass_calibration fieldCalibration;
static NSString *const compassProfileKey = @"HakiOSCompassProfileV1";
static void (*native_start)(CLLocationManager *, SEL);
static void (*native_stop)(CLLocationManager *, SEL);
static CLHeading *(*native_heading)(CLLocationManager *, SEL);

static void compass_note(const char *text)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) {
		(void)write(fd, text, strlen(text));
		close(fd);
	}
}

static void compass_rejection(CompassUpdates *updates, const char *reason, double field,
    int mag_quality, int hub_quality, unsigned hub_fields)
{
	CFTimeInterval now = NSProcessInfo.processInfo.systemUptime;
	if (now < updates.nextDiagnosis)
		return;
	updates.nextDiagnosis = now + 8;
	char note[224];
	snprintf(note, sizeof(note), "hakios: Compass rejected %s: field %.1f uT, mag quality %d, "
	    "cal quality %d fields %#x, %u poses, fitted field %.1f uT\n", reason, field, mag_quality,
	    hub_quality, hub_fields, fieldCalibration.count, fieldCalibration.profile.field_strength);
	compass_note(note);
}

static bool is_fresh(uint64_t timestamp)
{
	uint64_t now = mach_absolute_time();
	mach_timebase_info_data_t clock;
	return timestamp != 0 && timestamp <= now && mach_timebase_info(&clock) == KERN_SUCCESS &&
	    clock.denom != 0 && (double)(now - timestamp) * clock.numer / clock.denom < 500000000;
}

static bool may_read_heading(CLLocationManager *manager)
{
	CLAuthorizationStatus status = manager.authorizationStatus;
	return (status == kCLAuthorizationStatusAuthorizedAlways || status == kCLAuthorizationStatusAuthorizedWhenInUse) &&
	    UIApplication.sharedApplication.applicationState == UIApplicationStateActive;
}

static bool new_heading(CLLocationManager *manager, CompassUpdates *updates, struct client_heading *heading)
{
	struct compass_attitude attitude;
	struct hakios_motion_x motion;
	size_t size = sizeof(motion);
	bool have_field = sysctlbyname("kern.hakios.motion", &motion, &size, NULL, 0) == 0 &&
	    size == sizeof(motion) && motion.version == MOTION_VERSION &&
	    is_fresh(motion.sample[MOTION_COMPASS].time);
	double x = 0, y = 1;
	switch (manager.headingOrientation) {
	case CLDeviceOrientationLandscapeLeft: x = 1; y = 0; break;
	case CLDeviceOrientationLandscapeRight: x = -1; y = 0; break;
	case CLDeviceOrientationPortraitUpsideDown: y = -1; break;
	default: break;
	}
	float field[3] = { 0 };
	if (have_field) {
		memcpy(field, motion.sample[MOTION_COMPASS].v, sizeof(field));
		double magnitude = compass_field_strength(field);
		have_field = isfinite(magnitude) && magnitude > 0;
		if (have_field) {
			heading->x = field[0];
			heading->y = field[1];
			heading->z = field[2];
			heading->magnitude = magnitude;
		}
	}
	size = sizeof(attitude);
	const unsigned magnetic_rotation = 1u << MOTION_MAGNETIC_ROTATION;
	const struct attitude_sample *sample = &attitude.sample[0];
	bool fused = sysctlbyname("kern.hakios.attitude", &attitude, &size, NULL, 0) == 0 && size == sizeof(attitude) &&
	    attitude.version == 1 && (attitude.found & attitude.streaming & magnetic_rotation) &&
	    sample->count != 0 && sample->accuracy >= 1 && sample->accuracy <= 3 && is_fresh(sample->time) &&
	    compass_heading(sample->quaternion, x, y, &heading->magnetic);
	uint64_t timestamp;
	int accuracy;
	if (fused) {
		timestamp = sample->time;
		accuracy = sample->accuracy;
	} else if (have_field) {
		timestamp = motion.sample[MOTION_COMPASS].time;
		accuracy = motion.sample[MOTION_COMPASS].accuracy;
	} else {
		compass_rejection(updates, "missing fresh magnetic sample", 0, -1, -1, 0);
		return false;
	}
	if (timestamp <= updates.lastSample) {
		return false;
	}
	if (!fused) {
		float accel[3];
		if (!is_fresh(motion.sample[MOTION_ACCEL].time)) {
			compass_rejection(updates, "stale accelerometer", heading->magnitude, accuracy, -1, 0);
			return false;
		}
		memcpy(accel, motion.sample[MOTION_ACCEL].v, sizeof(accel));
		struct compass_hub_calibration hub = {0};
		size = sizeof(hub);
		bool have_hub = sysctlbyname("kern.hakios.mag_calibration", &hub, &size, NULL, 0) == 0 &&
		    size == sizeof(hub) && hub.version == 1;
		int hub_quality = have_hub ? (int)hub.accuracy : -1;
		bool calibrated = have_hub && compass_hub_correct(&hub, field);
		if (calibrated) {
			accuracy = hub.accuracy;
		} else if (heading->magnitude > 120 || fieldCalibration.count != 0 ||
		    fieldCalibration.profile.field_strength != 0) {
			bool profile_changed;
			calibrated = compass_calibrate(&fieldCalibration, field, accel, &profile_changed);
			if (profile_changed) {
				NSData *data = [NSData dataWithBytes:&fieldCalibration.profile length:sizeof(fieldCalibration.profile)];
				[NSUserDefaults.standardUserDefaults setObject:data forKey:compassProfileKey];
				compass_note("hakios: Compass saved a validated magnetic calibration profile\n");
			}
			if (calibrated)
				accuracy = 1;
		}
		if (heading->magnitude > 120 && !calibrated) {
			compass_rejection(updates, "strong uncorrected field", heading->magnitude, accuracy, hub_quality, hub.fields);
			if (!updates.reportedInterference) {
				updates.reportedInterference = YES;
				compass_note("hakios: Compass is collecting rotations to calibrate a strong magnetic bias\n");
			}
			return false;
		}
		if ((!calibrated && (accuracy < 1 || accuracy > 3)) ||
		    !compass_field_heading(field, accel, x, y, &heading->magnetic)) {
			compass_rejection(updates, !calibrated && (accuracy < 1 || accuracy > 3) ?
			    "magnetometer quality" : "horizontal projection", heading->magnitude, accuracy, hub_quality, hub.fields);
			return false;
		}
		if (calibrated) {
			heading->x = field[0];
			heading->y = field[1];
			heading->z = field[2];
			heading->magnitude = compass_field_strength(field);
		}
	}
	heading->true_heading = -1;
	/* SSC reports calibration grades, so use conservative accuracy estimates. */
	const double estimate[] = { 0, 60, 35, 20 };
	heading->accuracy = estimate[accuracy];
	heading->calibration = accuracy;
	heading->timestamp = CFAbsoluteTimeGetCurrent();
	updates.lastSample = timestamp;
	return true;
}

static bool recent_heading(CLHeading *heading)
{
	NSDate *timestamp = heading.timestamp;
	return timestamp != nil &&
	    compass_heading_usable(heading.magneticHeading, heading.headingAccuracy, timestamp.timeIntervalSinceNow);
}

static void compass_tick(CLLocationManager *manager, CompassUpdates *updates)
{
	CLHeading *native = native_heading(manager, @selector(heading));
	if (!may_read_heading(manager) || recent_heading(native)) {
		updates.latest = nil;
		return;
	}
	struct client_heading reading = { 0 };
	if (!new_heading(manager, updates, &reading)) {
		return;
	}
	CLHeading *previous = updates.latest;
	CLHeading *heading = [[CLHeading alloc] initWithClientHeading:reading];
	if (heading == nil) {
		return;
	}
	double change = previous == nil ? 360 : fabs(remainder(reading.magnetic - previous.magneticHeading, 360));
	if (change >= manager.headingFilter || !recent_heading(previous)) {
		updates.latest = heading;
		id<CLLocationManagerDelegate> delegate = manager.delegate;
		if ([delegate respondsToSelector:@selector(locationManager:didUpdateHeading:)]) {
			[delegate locationManager:manager didUpdateHeading:heading];
			if (!updates.delivered) {
				updates.delivered = YES;
				compass_note("hakios: Compass received a calibrated magnetic heading from SSC\n");
			}
		}
	}
}

static void start_heading(CLLocationManager *manager, SEL command)
{
	native_start(manager, command);
	if (objc_getAssociatedObject(manager, &update_key) != nil) {
		return;
	}
	CompassUpdates *updates = [CompassUpdates new];
	objc_setAssociatedObject(manager, &update_key, updates, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	__weak CLLocationManager *weak_manager = manager;
	__weak CompassUpdates *weak_updates = updates;
	updates.timer = [NSTimer timerWithTimeInterval:0.2 repeats:YES block:^(NSTimer *timer) {
		CLLocationManager *live_manager = weak_manager;
		CompassUpdates *live_updates = weak_updates;
		if (live_manager != nil && live_updates != nil) {
			compass_tick(live_manager, live_updates);
		} else {
			[timer invalidate];
		}
	}];
	if (NSThread.isMainThread) {
		[NSRunLoop.mainRunLoop addTimer:updates.timer forMode:NSRunLoopCommonModes];
	} else {
		dispatch_async(dispatch_get_main_queue(), ^{
			NSTimer *timer = weak_updates.timer;
			if (timer != nil) {
				[NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
			}
		});
	}
}

static void stop_heading(CLLocationManager *manager, SEL command)
{
	objc_setAssociatedObject(manager, &update_key, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	native_stop(manager, command);
}

static CLHeading *latest_heading(CLLocationManager *manager, SEL command)
{
	CLHeading *native = native_heading(manager, command);
	CompassUpdates *updates = objc_getAssociatedObject(manager, &update_key);
	return NSThread.isMainThread && !recent_heading(native) && recent_heading(updates.latest) && may_read_heading(manager)
	    ? updates.latest : native;
}

__attribute__((constructor)) static void install_compass(void)
{
	if (strcmp(getprogname(), "Compass") != 0) {
		return;
	}
	Method initializer = class_getInstanceMethod(CLHeading.class, @selector(initWithClientHeading:));
	char *argument = initializer == NULL ? NULL : method_copyArgumentType(initializer, 2);
	bool known = argument != NULL && strcmp(argument, "{?=ddddddddddi}") == 0;
	free(argument);
	Method start = class_getInstanceMethod(CLLocationManager.class, @selector(startUpdatingHeading));
	Method stop = class_getInstanceMethod(CLLocationManager.class, @selector(stopUpdatingHeading));
	Method heading = class_getInstanceMethod(CLLocationManager.class, @selector(heading));
	if (known && start != NULL && stop != NULL && heading != NULL) {
		NSData *data = [NSUserDefaults.standardUserDefaults dataForKey:compassProfileKey];
		struct compass_profile profile;
		if (data.length == sizeof(profile)) {
			[data getBytes:&profile length:sizeof(profile)];
			if (compass_profile_valid(&profile))
				fieldCalibration.profile = profile;
		}
		native_heading = (void *)method_getImplementation(heading);
		native_stop = (void *)method_getImplementation(stop);
		native_start = (void *)method_getImplementation(start);
		method_setImplementation(heading, (IMP)latest_heading);
		method_setImplementation(stop, (IMP)stop_heading);
		method_setImplementation(start, (IMP)start_heading);
		compass_note("hakios: Compass magnetic heading fallback is available\n");
	} else {
		compass_note("hakios: Compass heading ABI is unavailable\n");
	}
}
