/* iOS 16.5 (20F66) gpsd's ABI 24.00 device, backed by the Enchilada QMI LOC driver. */
#include "gnss16_fix.h"

#include <cerrno>
#include <dispatch/dispatch.h>
#include <functional>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach_time.h>
#include <memory>
#include <os/log.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <vector>

extern "C" bool MGIsDeviceOfType(const void *type);

static uintptr_t gpsdLocSelector()
{
	if (strcmp(getprogname(), "gpsd") != 0)
		return 0;
	const auto *header = reinterpret_cast<const mach_header_64 *>(_dyld_get_image_header(0));
	if (!header || header->magic != MH_MAGIC_64)
		return 0;
	const uint8_t expected[] = {0x1a, 0x20, 0x5f, 0x03, 0xff, 0x07, 0x3c, 0x68,
	    0x9d, 0x0d, 0xc4, 0x71, 0x95, 0x5a, 0x51, 0x5c};
	const auto *cursor = reinterpret_cast<const uint8_t *>(header + 1);
	size_t remaining = header->sizeofcmds;
	for (uint32_t i = 0; i < header->ncmds && remaining >= sizeof(load_command); ++i) {
		const auto *command = reinterpret_cast<const load_command *>(cursor);
		if (command->cmdsize < sizeof(*command) || command->cmdsize > remaining)
			break;
		if (command->cmd == LC_UUID && command->cmdsize == sizeof(uuid_command)) {
			const auto *uuid = reinterpret_cast<const uuid_command *>(cursor);
			// The 20F66 classifier's last case selects the ABI 24.00 vendor-library path.
			return memcmp(uuid->uuid, expected, sizeof(expected)) == 0 ?
			    reinterpret_cast<uintptr_t>(header) + 0xbae88 : 0;
		}
		cursor += command->cmdsize;
		remaining -= command->cmdsize;
	}
	return 0;
}

static bool gpsdUsesLoc(const void *type)
{
	if (MGIsDeviceOfType(type))
		return true;
	static const uintptr_t selector = gpsdLocSelector();
	if (selector != 0 && reinterpret_cast<uintptr_t>(__builtin_return_address(0)) == selector) {
		int requested = 0;
		size_t size = sizeof(requested);
		if (sysctlbyname("kern.hakios.gnss_run", &requested, &size, nullptr, 0) == 0 && size == sizeof(requested)) {
			os_log(OS_LOG_DEFAULT, "HakiOS GNSS selected the modem adapter for gpsd");
			return true;
		}
	}
	return false;
}

__attribute__((used, section("__DATA,__interpose"))) static const struct {
	decltype(&MGIsDeviceOfType) replacement, original;
} gpsdInterpose = {gpsdUsesLoc, MGIsDeviceOfType};

namespace gnss16 {

constexpr unsigned deviceVersion = 2400;
enum Result : int { success = 1, unsupported = 7 };
using Done = std::function<void(Result)>;
using Bytes = std::vector<unsigned char>;
using NmeaHandler = std::function<void(std::vector<std::string> &&)>;

/* These report types are left empty in callbacks until the modem exports them. */
struct MeasurementReport {};
struct Satellite {};
struct ReceiverBandCorrections {};
struct TimeConversionInfo {};
struct KlobucharModelParameters {};
using Report = std::function<void(std::unique_ptr<Fix>, std::unique_ptr<MeasurementReport>,
    std::vector<Satellite> &&, std::vector<ReceiverBandCorrections> &&,
    std::unique_ptr<TimeConversionInfo>, std::unique_ptr<KlobucharModelParameters>)>;

struct DecodedEphemeris;
struct DecodedRti;
struct PositionAssistOrigin;
struct TimeTransferData;
struct SensorSample3Axis;
struct PowerMeasurement;
struct EmergencyConfig;
struct EmergencySummary;
struct EmergencyPosition;
struct EmergencyMeasurement;
struct EmergencyMeasurementWithEstimate;
struct EmergencyRequest;
struct EmergencyContext;
struct AssistanceNeeded;
struct GpsReferenceTime;
struct ReferenceLocation;
struct GpsNavigationModel;
struct GpsAcquisition;
struct CellFTAssistanceRequest;
struct CellFTAssistance;
struct SuplInit;
struct SuplContext;
struct SuplLocationId;
struct SuplSessionStatus;
struct SuplWlanMeasurementList;

template<typename T>
using OnReport = std::function<Result(const T &)>;

namespace {

struct KernelHint {
	uint32_t version, kind;
	uint64_t latitude, longitude;
	uint32_t horizontalAccuracy, uncertaintyMilliseconds;
	int64_t utcMilliseconds;
	uint32_t source, reserved;
};
static_assert(sizeof(KernelHint) == 48);

uint64_t clockNanoseconds()
{
	static const mach_timebase_info_data_t base = [] {
		mach_timebase_info_data_t result{};
		mach_timebase_info(&result);
		return result;
	}();
	if (!base.denom)
		return 0;
	return (static_cast<__uint128_t>(mach_continuous_time()) * base.numer) / base.denom;
}

int64_t utcMilliseconds()
{
	struct timeval now{};
	gettimeofday(&now, nullptr);
	return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_usec / 1000;
}

bool requestSession(int wanted)
{
	if (sysctlbyname("kern.hakios.gnss_run", nullptr, nullptr, &wanted, sizeof(wanted)) != 0) {
		os_log_error(OS_LOG_DEFAULT, "HakiOS GNSS session request failed: %{public}d", errno);
		return false;
	}
	return true;
}

struct Session {
	dispatch_queue_t queue = dispatch_queue_create("com.hakios.gnss16", DISPATCH_QUEUE_SERIAL);
	dispatch_source_t timer = nullptr;
	Report report;
	int64_t lastFix = 0;
	bool delivered = false;

	~Session()
	{
		dispatch_release(queue);
	}

	void tick()
	{
		KernelFix kernel{};
		size_t size = sizeof(kernel);
		if (!report || sysctlbyname("kern.hakios.gnss", &kernel, &size, nullptr, 0) != 0 ||
		    size != sizeof(kernel) || kernel.utcMilliseconds <= lastFix)
			return;
		auto fix = std::make_unique<Fix>();
		if (!translate(kernel, utcMilliseconds(), clockNanoseconds(), *fix))
			return;
		lastFix = kernel.utcMilliseconds;
		if (!delivered) {
			os_log(OS_LOG_DEFAULT, "HakiOS GNSS delivered a modem fix (%{public}u satellites)",
			    kernel.satellites);
			delivered = true;
		}
		report(std::move(fix), nullptr, {}, {}, nullptr, nullptr);
	}
};

} // namespace

/* Member order is the stock 20F66 device's 61-entry vtable, including both destructors. */
class Device final {
public:
	explicit Device(const Done &ready)
	{
		Done callback = ready;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 10), state->queue, ^{
			if (callback)
				callback(success);
		});
	}

	virtual unsigned getObjectVersionNumber() { return deviceVersion; }
	virtual ~Device()
	{
		auto owned = state;
		dispatch_async(owned->queue, ^{ stopSession(*owned); });
	}
	virtual void reset(Done done) { answer(done); }
	virtual void clear(Done done) { answer(done); }
	virtual void deleteGnssData(unsigned long long, Done done) { answer(done); }
	virtual void start(unsigned long long, Done accepted, Done completed)
	{
		auto owned = state;
		dispatch_async(owned->queue, ^{
			if (owned->timer) {
				if (accepted) accepted(success);
				if (completed) completed(success);
				return;
			}
			if (!requestSession(1)) {
				if (accepted) accepted(unsupported);
				return;
			}
			owned->timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, owned->queue);
			if (!owned->timer) {
				requestSession(0);
				if (accepted) accepted(unsupported);
				return;
			}
			owned->lastFix = 0;
			owned->delivered = false;
			std::weak_ptr<Session> weak = owned;
			dispatch_source_set_event_handler(owned->timer, ^{
				if (auto active = weak.lock())
					active->tick();
			});
			dispatch_source_set_timer(owned->timer, dispatch_time(DISPATCH_TIME_NOW, 0),
			    NSEC_PER_SEC, NSEC_PER_SEC / 10);
			dispatch_resume(owned->timer);
			os_log(OS_LOG_DEFAULT, "HakiOS GNSS requested a satellite session");
			if (accepted) accepted(success);
			if (completed) completed(success);
		});
	}
	virtual void stop(Done accepted, Done completed)
	{
		auto owned = state;
		dispatch_async(owned->queue, ^{
			if (accepted) accepted(success);
			bool stopped = stopSession(*owned);
			if (completed) completed(stopped ? success : unsupported);
		});
	}
	virtual void setPVTMReport(bool, bool, bool, bool, bool, bool, Report report, Done done)
	{
		auto owned = state;
		dispatch_async(owned->queue, ^{
			owned->report = report;
			if (done) done(success);
		});
	}
	virtual void injectAssistanceFile(Bytes &&, unsigned, std::function<void(DecodedEphemeris &&)>, Done d) { answer(d); }
	virtual void injectRtiFile(Bytes &&, std::function<void(DecodedRti &&)>, Done d) { answer(d); }
	virtual void injectSvidBlocklist(const void *, Done d) { answer(d); }
	virtual void injectAssistancePosition(double lat, double lon, bool, double, double, double hacc,
	    double, double, unsigned, unsigned long long, unsigned, const PositionAssistOrigin &, Done d)
	{
		if (!std::isfinite(lat) || std::fabs(lat) > 90 || !std::isfinite(lon) || std::fabs(lon) > 180 ||
		    !std::isfinite(hacc) || hacc <= 0 || hacc > 1000000) {
			answer(d);
			return;
		}
		KernelHint hint{1, 1, unpack<uint64_t>(lat), unpack<uint64_t>(lon),
		    unpack<uint32_t>(static_cast<float>(hacc)), 0, utcMilliseconds(), 6, 0};
		giveHint(hint, d);
	}
	virtual void injectAssistanceTime(unsigned long long gpsNs, unsigned long long uncertaintyNs,
	    unsigned long long timestampNs, Done d)
	{
		uint64_t clock = clockNanoseconds();
		if (!clock || gpsNs < 1000000000000000000ULL || timestampNs > clock ||
		    clock - timestampNs > 3600ull * NSEC_PER_SEC || uncertaintyNs > 60000ull * NSEC_PER_MSEC) {
			answer(d);
			return;
		}
		int64_t utc = static_cast<int64_t>(gpsNs / NSEC_PER_MSEC) + 315964800000LL - 18000LL +
		    static_cast<int64_t>((clock - timestampNs) / NSEC_PER_MSEC);
		KernelHint hint{1, 2, 0, 0, 0, static_cast<uint32_t>(uncertaintyNs / NSEC_PER_MSEC + 1), utc, 0, 0};
		giveHint(hint, d);
	}
	virtual void setNmeaHandler(unsigned long long, NmeaHandler, Done d) { answer(d); }
	virtual void startTimeTransferSession(std::function<void(Result, TimeTransferData)>, Done d, Done) { answer(d); }
	virtual void stopTimeTransferSession(Done d) { answer(d); }
	virtual void setAssistanceAccel(std::vector<SensorSample3Axis> &&, Done d) { answer(d); }
	virtual void setAssistanceGyro(std::vector<SensorSample3Axis> &&, Done d) { answer(d); }
	virtual void setAssistanceDem(unsigned long long, double, double, Done d) { answer(d); }
	virtual void setAssistanceMapVector(unsigned long long, double, double, bool, double, double, double,
	    double, bool, bool, bool, bool, bool, Done d) { answer(d); }
	virtual void setAssistanceMotionActivityContext(unsigned long long, unsigned, unsigned, unsigned, Done d) { answer(d); }
	virtual void setAssistanceMountState(unsigned long long, unsigned, Done d) { answer(d); }
	virtual void setAssistanceSignalEnvironment(unsigned, Done d) { answer(d); }
	virtual void setAssistanceSpeedConstraint(unsigned long long, double, double, double, Done d) { answer(d); }
	virtual void setAssistanceAlongTrackVelocity(unsigned long long, double, double, Done d) { answer(d); }
	virtual void setThermalRiskState(unsigned long long, unsigned, Done d) { answer(d); }
	virtual void setPowerReport(std::function<void(std::unique_ptr<PowerMeasurement>)>, Done d) { answer(d); }
	virtual void setConfigSimulatorMode(bool, int, bool, Done d) { answer(d); }
	virtual void setConfigEnableGnssConstellations(unsigned, Done d) { answer(d); }
	virtual void setConfigRfBandEnable(bool, bool, Done d) { answer(d); }
	virtual void setConfigDutyCycling(bool, Done d) { answer(d); }
	virtual void setConfigNetworkFreqAssistance(bool, Done d) { answer(d); }
	virtual void setConfigCoexistence(unsigned long long, Done d) { answer(d); }
	virtual void setConfigDisableBroadcastEphemeris(unsigned, Done d) { answer(d); }
	virtual void startEmergencyPreemptiveSession(unsigned long long, Done d, Done) { answer(d); }
	virtual void stopEmergencyPreemptiveSession(Done d, Done) { answer(d); }
	virtual void setEmergencyConfig(const EmergencyConfig &, Done d) { answer(d); }
	virtual void setEmergencySessionSummaryReport(OnReport<EmergencySummary>, Done d) { answer(d); }
	virtual void setEmergencyPositionReport(OnReport<EmergencyPosition>, Done d) { answer(d); }
	virtual void setEmergencyMeasurementReport(OnReport<EmergencyMeasurement>, Done d) { answer(d); }
	virtual void setEmergencyMeasurementWithEstimateReport(OnReport<EmergencyMeasurementWithEstimate>, Done d) { answer(d); }
	virtual void startEmergencyPositionRequest(const EmergencyRequest &, const EmergencyContext &, Done d) { answer(d); }
	virtual void startEmergencyPositionRequest(const EmergencyRequest &, Done d) { answer(d); }
	virtual void stopEmergencyPositionRequest(unsigned, Done d) { answer(d); }
	virtual void setNwAssistanceNeededReport(OnReport<AssistanceNeeded>, Done d) { answer(d); }
	virtual void setNwAssistanceGpsRefTime(const GpsReferenceTime &, Done d) { answer(d); }
	virtual void setNwAssistanceRefPosition(const ReferenceLocation &, Done d) { answer(d); }
	virtual void setNwAssistanceGpsEphemeris(const GpsNavigationModel &, Done d) { answer(d); }
	virtual void setNwAssistanceGpsAcquisition(const GpsAcquisition &, Done d) { answer(d); }
	virtual void setFtAssistanceNeededReport(std::function<void(const CellFTAssistanceRequest &)>, Done d) { answer(d); }
	virtual void injectFTAssistance(const CellFTAssistance &, Done d) { answer(d); }
	virtual Result decodeSuplInit(const Bytes &, SuplInit &) { return unsupported; }
	virtual void setSuplInit(const Bytes &, const SuplContext &, Done d) { answer(d); }
	virtual void setSuplInit(const Bytes &, Done d) { answer(d); }
	virtual void setSuplLocationIdNeededReport(std::function<Result()>, Done d) { answer(d); }
	virtual void setSuplLocationId(const SuplLocationId &, Done d) { answer(d); }
	virtual void abortSuplSession(Done d) { answer(d); }
	virtual void setSuplSessionStatusReport(OnReport<SuplSessionStatus>, Done d) { answer(d); }
	virtual void setSuplWlanMeasurementNeededReport(std::function<Result()>, Done d) { answer(d); }
	virtual void setSuplWlanMeasurements(const SuplWlanMeasurementList &, Done d) { answer(d); }

private:
	static bool stopSession(Session &session)
	{
		if (!session.timer)
			return true;
		dispatch_source_cancel(session.timer);
		dispatch_release(session.timer);
		session.timer = nullptr;
		return requestSession(0);
	}

	void answer(const Done &done, Result result = unsupported)
	{
		if (!done)
			return;
		Done callback = done;
		dispatch_async(state->queue, ^{ callback(result); });
	}

	void giveHint(const KernelHint &hint, const Done &done)
	{
		KernelHint copy = hint;
		bool accepted = sysctlbyname("kern.hakios.gnss_inject", nullptr, nullptr, &copy, sizeof(copy)) == 0;
		answer(done, accepted ? success : unsupported);
	}

	std::shared_ptr<Session> state = std::make_shared<Session>();
};

} // namespace gnss16

extern "C" __attribute__((visibility("default"))) int getGnssDeviceVersion()
{
	return gnss16::deviceVersion;
}

extern "C" __attribute__((visibility("default"))) const char *getVersionString()
{
	return "HakiOS Qualcomm QMI LOC (iOS 16.5)";
}

extern "C" __attribute__((visibility("default"))) gnss16::Device *newGnssDevice(
    void *, void *, const gnss16::Done *ready)
{
	os_log(OS_LOG_DEFAULT, "HakiOS GNSS 24.00 device created");
	return new gnss16::Device(ready ? *ready : gnss16::Done());
}
