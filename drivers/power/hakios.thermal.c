/*
 * Read-only SDM845 TSENS monitor for OnePlus 6 (enchilada).
 *
 * This driver reads the two SDM845 temperature-monitor (TM) register windows.
 * It does not configure TSENS, touch SROT calibration registers, change trip
 * thresholds, request clocks, or alter CPU/GPU frequency. The boot firmware
 * must already have left the sensors measuring; if the valid bits are clear,
 * this driver reports that rather than trying to initialize the hardware.
 *
 * Device-tree layout (Linux arch/arm64/boot/dts/qcom/sdm845.dtsi):
 *   TSENS0: TM 0x0c263000, SROT 0x0c222000, 13 sensors
 *   TSENS1: TM 0x0c265000, SROT 0x0c223000,  8 sensors
 *
 * Only the TM windows are mapped here. In the v2 register layout, each
 * sensor's status word is at 0xa0 + 4 * sensor. Bits [11:0] hold the signed
 * temperature in tenths of a degree C, and bit 21 means the sample is valid.
 * No status/threshold/interrupt registers are written.
 *
 * Starts automatically when CONFIG_HAKIOS_THERMAL is built in. thermal=0
 * explicitly disables it. Optional boot arguments:
 *   thermal_poll=<ms>  polling interval (200..60000; default 2000)
 *   thermal_log=<s>    periodic summary interval (0: only first sample and
 *                      when crossing another 5 C step above 60 C; default 60)
 *   thermal_tm0=<pa>   override TSENS0 TM physical address
 *   thermal_tm1=<pa>   override TSENS1 TM physical address
 *
 * Sysctls under kern.hakios:
 *   thermal_max_mc    hottest valid sensor, in millidegrees C
 *   thermal_hottest   name of that sensor
 *   thermal_sensors   all valid sensor readings, in degrees C
 *   thermal_reads     number of polling passes
 *   thermal_valid     number of valid sensors in the latest pass
 *
 * First bring-up is intentionally monitor-only. No automatic shutdown or
 * throttling is attempted by this driver.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void loader_log_putc(char c);

SYSCTL_DECL(_kern_hakios);

static int say(const char *format, ...) __printflike(1, 2);

static int
say(const char *format, ...)
{
	char line[900];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);

	for (const char *c = line; *c != '\0'; c++) {
		loader_log_putc(*c);
	}
	return printf("%s", line);
}

#define TM_SIZE                 0x200u
#define TM_STATUS(sensor)       (0x0a0u + 4u * (sensor))
#define TM_VALID                (1u << 21)
#define TEMP_MIN_TENTHS         (-400)
#define TEMP_MAX_TENTHS         1600
#define TSENS0_PA               0x0c263000u
#define TSENS1_PA               0x0c265000u

struct thermal_sensor {
	const char *name;
	uint8_t block;
	uint8_t number;
};

/* Sensor IDs and names follow sdm845.dtsi thermal-zones. */
static const struct thermal_sensor sensors[] = {
	{ "aoss-0",       0, 0 },
	{ "cpu-0",        0, 1 },
	{ "cpu-1",        0, 2 },
	{ "cpu-2",        0, 3 },
	{ "cpu-3",        0, 4 },
	{ "cpuss-0",      0, 5 },
	{ "cpuss-1",      0, 6 },
	{ "cpu-4",        0, 7 },
	{ "cpu-5",        0, 8 },
	{ "cpu-6",        0, 9 },
	{ "cpu-7",        0, 10 },
	{ "gpu-top",      0, 11 },
	{ "gpu-bottom",   0, 12 },
	{ "aoss-1",       1, 0 },
	{ "q6-modem",     1, 1 },
	{ "memory",       1, 2 },
	{ "wlan",         1, 3 },
	{ "q6-hvx",       1, 4 },
	{ "camera",       1, 5 },
	{ "video",        1, 6 },
	{ "modem",        1, 7 },
};

#define NSENSORS ((unsigned)(sizeof(sensors) / sizeof(sensors[0])))

static vm_offset_t tm_va[2];
static uint32_t tm_pa[2] = { TSENS0_PA, TSENS1_PA };
static uint32_t poll_ms = 2000;
static uint32_t log_seconds = 60;
static uint64_t last_log;
static uint64_t reads;
static int last_step;

static int thermal_max_mc = -273000;
static char thermal_hottest[24] = "";
static char thermal_list[NSENSORS * 24 + 8] = "";
static int thermal_reads_value;
static int thermal_valid_value;

SYSCTL_INT(_kern_hakios, OID_AUTO, thermal_max_mc, CTLFLAG_RD | CTLFLAG_LOCKED,
    &thermal_max_mc, 0, "hottest valid TSENS reading in millidegrees C (-273000: none)");
SYSCTL_STRING(_kern_hakios, OID_AUTO, thermal_hottest, CTLFLAG_RD | CTLFLAG_LOCKED,
    thermal_hottest, 0, "name of the hottest valid TSENS sensor");
SYSCTL_STRING(_kern_hakios, OID_AUTO, thermal_sensors, CTLFLAG_RD | CTLFLAG_LOCKED,
    thermal_list, 0, "valid TSENS readings in degrees C");
SYSCTL_INT(_kern_hakios, OID_AUTO, thermal_reads, CTLFLAG_RD | CTLFLAG_LOCKED,
    &thermal_reads_value, 0, "number of TSENS polling passes");
SYSCTL_INT(_kern_hakios, OID_AUTO, thermal_valid, CTLFLAG_RD | CTLFLAG_LOCKED,
    &thermal_valid_value, 0, "number of valid sensors in the latest TSENS pass");

/* Other drivers may query the hottest temperature; -273000 means not read. */
int
hakios_thermal_max_mc(void)
{
	return thermal_max_mc;
}

static thread_call_t thermal_call;

static void
format_temp(char *out, size_t size, int32_t tenths)
{
	int whole = tenths / 10;
	int fraction = tenths % 10;

	snprintf(out, size, "%s%d.%d", (tenths < 0 && whole == 0) ? "-" : "",
	    whole, fraction < 0 ? -fraction : fraction);
}

static void
thermal_sample(void)
{
	int32_t hottest = INT32_MIN;
	unsigned hottest_sensor = 0;
	unsigned valid = 0;
	char list[sizeof(thermal_list)];
	char temperature[16];

	list[0] = '\0';

	for (unsigned i = 0; i < NSENSORS; i++) {
		const struct thermal_sensor *sensor = &sensors[i];
		uint32_t status = *(volatile uint32_t *)(tm_va[sensor->block] +
		    TM_STATUS(sensor->number));
		int32_t value = (int32_t)(status << 20) >> 20;

		if ((status & TM_VALID) == 0 || value < TEMP_MIN_TENTHS ||
		    value > TEMP_MAX_TENTHS) {
			continue;
		}

		valid++;
		if (value > hottest) {
			hottest = value;
			hottest_sensor = i;
		}

		format_temp(temperature, sizeof(temperature), value);
		if (strlen(list) + strlen(sensor->name) + strlen(temperature) + 3 < sizeof(list)) {
			strlcat(list, sensor->name, sizeof(list));
			strlcat(list, "=", sizeof(list));
			strlcat(list, temperature, sizeof(list));
			strlcat(list, " ", sizeof(list));
		}
	}

	reads++;
	thermal_reads_value = (int)reads;
	thermal_valid_value = (int)valid;

	if (valid == 0) {
		thermal_max_mc = -273000;
		thermal_hottest[0] = '\0';
		thermal_list[0] = '\0';
		if (reads == 1) {
			say("thermal: no valid readings yet (0 of %u sensors); TSENS may not be running\n",
			    NSENSORS);
		}
		return;
	}

	strlcpy(thermal_list, list, sizeof(thermal_list));
	strlcpy(thermal_hottest, sensors[hottest_sensor].name, sizeof(thermal_hottest));
	thermal_max_mc = hottest * 100;

	uint64_t now = mach_absolute_time();
	uint64_t elapsed_ns = 0;
	int step = hottest >= 600 ? hottest / 50 : 0;

	if (last_log != 0) {
		absolutetime_to_nanoseconds(now - last_log, &elapsed_ns);
	}
	if (step > last_step || last_log == 0 ||
	    (log_seconds != 0 && elapsed_ns / NSEC_PER_SEC >= log_seconds)) {
		format_temp(temperature, sizeof(temperature), hottest);
		say("thermal: %u/%u sensors valid; hottest %s=%s C; %s\n",
		    valid, NSENSORS, sensors[hottest_sensor].name, temperature, thermal_list);
		last_log = now;
	}
	last_step = step;
}

static void
thermal_tick(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	uint64_t deadline;

	thermal_sample();
	clock_interval_to_deadline(poll_ms, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(thermal_call, deadline);
}

__startup_func
static void
thermal_init(void)
{
	uint32_t enabled;
	uint32_t value;

	/* Built-in means enabled by default. Only thermal=0 opts out. */
	if (PE_parse_boot_argn("thermal", &enabled, sizeof(enabled)) && enabled == 0) {
		say("thermal: disabled by thermal=0\n");
		return;
	}

	(void)PE_parse_boot_argn("thermal_tm0", &tm_pa[0], sizeof(tm_pa[0]));
	(void)PE_parse_boot_argn("thermal_tm1", &tm_pa[1], sizeof(tm_pa[1]));

	if (PE_parse_boot_argn("thermal_poll", &value, sizeof(value)) &&
	    value >= 200 && value <= 60000) {
		poll_ms = value;
	}
	if (PE_parse_boot_argn("thermal_log", &value, sizeof(value)) && value <= 86400) {
		log_seconds = value;
	}

	for (unsigned block = 0; block < 2; block++) {
		tm_va[block] = ml_io_map(tm_pa[block], TM_SIZE);
		if (tm_va[block] == 0) {
			say("thermal: cannot map TSENS%u TM window at %#x; monitor not started\n",
			    block, tm_pa[block]);
			return;
		}
	}

	thermal_call = thread_call_allocate(thermal_tick, NULL);
	if (thermal_call == NULL) {
		say("thermal: could not allocate polling callback; monitor not started\n");
		return;
	}

	say("thermal: read-only SDM845 monitor, %u sensors (TSENS0=%#x, TSENS1=%#x), poll=%u ms, periodic log=%u s\n",
	    NSENSORS, tm_pa[0], tm_pa[1], poll_ms, log_seconds);
	thermal_tick(NULL, NULL);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, thermal_init);
