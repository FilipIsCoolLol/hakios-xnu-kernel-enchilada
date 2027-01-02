#include "../userland/src/gnss16_fix.h"
#include <cassert>
#include <limits>

int main()
{
	constexpr int64_t now = 1767225600000LL;
	gnss16::KernelFix kernel{};
	kernel.version = 2;
	kernel.valid = 1;
	kernel.utcMilliseconds = now;
	kernel.latitude = gnss16::unpack<uint64_t>(0.0);
	kernel.longitude = gnss16::unpack<uint64_t>(-180.0);
	kernel.horizontalAccuracy = gnss16::unpack<uint32_t>(4.5f);
	kernel.fields = (1u << 4) | 15u;
	kernel.altitude = gnss16::unpack<uint32_t>(-18.f);
	kernel.verticalAccuracy = gnss16::unpack<uint32_t>(8.f);
	kernel.speed = gnss16::unpack<uint32_t>(3.f);
	kernel.course = gnss16::unpack<uint32_t>(270.f);

	gnss16::Fix report{};
	assert(gnss16::translate(kernel, now, 1000000000, report));
	assert(report.latitude == 0 && report.longitude == 180 && report.horizontalMajor == 4.5);
	assert(report.clockNs == 1000000000 && report.gpsNs == 1451260818000000000ULL);
	assert(report.altitude == -18 && report.verticalUncertainty == 8);
	assert(report.speed == 3 && report.course == 270);

	kernel.fields = (1u << 4);
	assert(gnss16::translate(kernel, now, 1000000000, report));
	assert(report.verticalUncertainty == 10000 && report.course == -1);
	kernel.utcMilliseconds = now - 11000;
	assert(!gnss16::translate(kernel, now, 1000000000, report));
	kernel.utcMilliseconds = now + 3000;
	assert(!gnss16::translate(kernel, now, 1000000000, report));
	kernel.utcMilliseconds = now;
	kernel.latitude = gnss16::unpack<uint64_t>(std::numeric_limits<double>::quiet_NaN());
	assert(!gnss16::translate(kernel, now, 1000000000, report));
	kernel.latitude = gnss16::unpack<uint64_t>(0.0);
	kernel.valid = 0;
	assert(!gnss16::translate(kernel, now, 1000000000, report));
}
