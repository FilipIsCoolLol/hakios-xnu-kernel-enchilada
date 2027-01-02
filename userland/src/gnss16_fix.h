#ifndef HAKIOS_GNSS16_FIX_H
#define HAKIOS_GNSS16_FIX_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gnss16 {

/* kern.hakios.gnss, version 2 (XNU bsd/sys/board/loc.h). */
struct KernelFix {
	uint32_t version, valid;
	uint64_t latitude, longitude;
	uint32_t altitude, horizontalAccuracy, verticalAccuracy, speed, course, fields;
	int64_t utcMilliseconds;
	uint32_t satellites, sessionStatus;
};
static_assert(sizeof(KernelFix) == 64);

/* gpsd 20F66's PVTM position, velocity and clock layout (GNSS device ABI 24.00). */
struct Fix {
	uint64_t gpsNs;
	float gpsUncertaintyNs;
	uint32_t gpsTimeValid;
	uint64_t reservedClock;
	uint64_t clockNs;
	double latitude, longitude, altitude, undulation, verticalUncertainty;
	double horizontalMajor, horizontalMinor, horizontalAzimuth;
	uint32_t source, reliability;
	uint64_t assistanceUsed;
	uint32_t content, padding;
	double speed, speedUncertainty, verticalSpeed, verticalSpeedUncertainty;
	double course, courseUncertainty;
	uint64_t flags;
	uint32_t technology, reserved;
};
static_assert(offsetof(Fix, clockNs) == 0x18);
static_assert(offsetof(Fix, latitude) == 0x20);
static_assert(offsetof(Fix, content) == 0x70);
static_assert(offsetof(Fix, speed) == 0x78);
static_assert(offsetof(Fix, flags) == 0xa8);
static_assert(offsetof(Fix, technology) == 0xb0);
static_assert(sizeof(Fix) == 0xb8);

template<typename Value, typename Bits>
Value unpack(Bits bits)
{
	static_assert(sizeof(Value) == sizeof(Bits));
	Value value;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

inline bool translate(const KernelFix &input, int64_t now, uint64_t clockNs, Fix &fix)
{
	constexpr int64_t gpsEpochMs = 315964800000LL;
	constexpr int64_t utcToGpsMs = 18000;
	constexpr uint32_t hasTime = 1u << 4;
	if (input.version != 2 || input.valid != 1 || !(input.fields & hasTime) ||
	    input.utcMilliseconds <= gpsEpochMs || input.utcMilliseconds > now + 2000 ||
	    input.utcMilliseconds < now - 10000 || clockNs == 0) {
		return false;
	}
	double latitude = unpack<double>(input.latitude);
	double longitude = unpack<double>(input.longitude);
	float horizontalAccuracy = unpack<float>(input.horizontalAccuracy);
	if (!std::isfinite(latitude) || !std::isfinite(longitude) || std::fabs(latitude) > 90 ||
	    std::fabs(longitude) > 180 || !std::isfinite(horizontalAccuracy) || horizontalAccuracy <= 0) {
		return false;
	}

	fix = {};
	fix.gpsNs = static_cast<uint64_t>(input.utcMilliseconds - gpsEpochMs + utcToGpsMs) * 1000000;
	fix.gpsUncertaintyNs = 1000000000.0f;
	fix.gpsTimeValid = 1;
	fix.clockNs = clockNs;
	fix.latitude = latitude;
	fix.longitude = longitude == -180 ? 180 : longitude;
	fix.horizontalMajor = horizontalAccuracy;
	fix.horizontalMinor = horizontalAccuracy;
	fix.verticalUncertainty = 10000;
	fix.speedUncertainty = 10000;
	fix.verticalSpeedUncertainty = 10000;
	fix.course = -1;
	fix.courseUncertainty = 180;
	float altitude = unpack<float>(input.altitude);
	float verticalAccuracy = unpack<float>(input.verticalAccuracy);
	float speed = unpack<float>(input.speed);
	float course = unpack<float>(input.course);
	if ((input.fields & 1u) && std::isfinite(altitude))
		fix.altitude = altitude;
	if ((input.fields & 3u) == 3u && std::isfinite(altitude) &&
	    std::isfinite(verticalAccuracy) && verticalAccuracy > 0)
		fix.verticalUncertainty = verticalAccuracy;
	if ((input.fields & 4u) && std::isfinite(speed) && speed >= 0)
		fix.speed = speed;
	if ((input.fields & 8u) && std::isfinite(course) && course >= 0 && course < 360)
		fix.course = course;
	fix.reliability = 25;
	return true;
}

} // namespace gnss16
#endif
