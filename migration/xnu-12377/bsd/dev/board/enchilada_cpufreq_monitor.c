/*
 * Read-only CPU frequency monitor for Qualcomm SDM845 (OnePlus 6 / enchilada).
 *
 * Four stages:
 *   1. Map the two SDM845 CPUFREQ-HW v1 domains and verify that each block is enabled.
 *   2. Decode the hardware LUTs and cross-check normal rows against the SDM845 OPP tables.
 *   3. Sample each domain's requested PERF_STATE row and its LMH current-vote frequency.
 *   4. Publish read-only kern.hakios sysctls and report changes / periodic samples.
 *
 * THIS DRIVER IS READ-ONLY. It never writes CPUFREQ-HW, GCC, PLL, voltage, or LMH registers.
 *
 * Register layout and frequency decoding follow Linux:
 *   drivers/cpufreq/qcom-cpufreq-hw.c (qcom_soc_data, LUT decoding, LMH current vote)
 *   arch/arm64/boot/dts/qcom/sdm845.dtsi (domain addresses, XO / GPLL0, CPU OPP tables)
 *   drivers/clk/qcom/gcc-sdm845.c and drivers/clk/qcom/clk-alpha-pll.c (Fabia GPLL0 rate)
 *
 * Domain 0 is CPUs 0-3. Domain 1 is CPUs 4-7. The frequency is shared within each domain.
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
#include "board.h"
#include "enchilada_defaults.h"

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void loader_log_putc(char c);

SYSCTL_DECL(_kern_hakios);

static int
say(const char *format, ...) __printflike(1, 2);

static int
say(const char *format, ...)
{
	char line[512];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	for (const char *c = line; *c != 0; c++) {
		loader_log_putc(*c);
	}
	return printf("%s", line);
}

/* SDM845 CPUFREQ-HW v1, as in Linux's qcom_soc_data. */
#define DOMAIN0_PA             0x17d43000UL
#define DOMAIN1_PA             0x17d45800UL
#define DOMAIN_SIZE             0x1400UL
#define REG_ENABLE              0x000
#define REG_DCVS_CTRL           0x0bc
#define REG_FREQ_LUT            0x110
#define REG_CURRENT_VOTE        0x704
#define REG_PERF_STATE          0x920
#define LUT_ROWS                40
#define LUT_STRIDE              32
#define LUT_SRC_SHIFT           30
#define LUT_SRC_MASK            0x3u
#define LUT_LVAL_MASK           0xffu
#define LUT_CORE_COUNT_SHIFT    16
#define LUT_CORE_COUNT_MASK     0x7u
#define LUT_TURBO_IND           1u

/* The SDM845 RPMh XO is 19.2 MHz. Linux calls this xo_rate. */
#define XO_KHZ                  19200u
#define XO_HZ                   19200000ULL

/* GCC's SDM845 node is at 0x00100000. GPLL0 is a Fabia PLL at offset zero. */
#define GCC_PA                  0x00100000UL
#define GCC_MAP_SIZE            0x100UL
#define GPLL0_LVAL              0x004
#define GPLL0_FRAC              0x038
#define GPLL0_FRAC_MASK         0xffffu
#define CPU_ALT_DIV             2u   /* qcom-cpufreq-hw.c: CLK_HW_DIV */

#define DEFAULT_POLL_MS         1000u
#define MIN_POLL_MS             200u
#define MAX_POLL_MS             60000u
#define DEFAULT_LOG_SECONDS     60u
#define MAX_LOG_SECONDS         86400u

/* OPPs in arch/arm64/boot/dts/qcom/sdm845.dtsi, in kHz. */
static const uint32_t silver_opps_khz[] = {
	300000, 403200, 480000, 576000, 652800, 748800, 825600, 902400, 979200,
	1056000, 1132800, 1228800, 1324800, 1420800, 1516800, 1612800, 1689600, 1766400
};

static const uint32_t gold_opps_khz[] = {
	300000, 403200, 480000, 576000, 652800, 748800, 825600, 902400, 979200,
	1056000, 1132800, 1209600, 1286400, 1363200, 1459200, 1536000, 1612800,
	1689600, 1766400, 1843200, 1920000, 1996800, 2092800, 2169600, 2246400,
	2323200, 2400000, 2476800, 2553600, 2649600, 2745600, 2803200
};

struct cpufreq_domain {
	vm_offset_t va;
	const char *name;
	const uint32_t *opps;
	uint32_t opp_count;
	uint32_t enabled;
	uint32_t per_core_dcvs;
	uint32_t lut_rows;
	uint32_t turbo_rows;
	uint32_t opp_mismatches;
	int state;
	int requested_khz;
	int requested_turbo;
	int lmh_khz;
	int valid;
	int last_state;
	int last_requested_khz;
	int last_lmh_khz;
};

static struct cpufreq_domain domains[2] = {
	{ .name = "silver/CPU0-3", .opps = silver_opps_khz,
	  .opp_count = (uint32_t)(sizeof(silver_opps_khz) / sizeof(silver_opps_khz[0])),
	  .state = -1, .requested_khz = -1, .lmh_khz = -1, .last_state = -2,
	  .last_requested_khz = -2, .last_lmh_khz = -2 },
	{ .name = "gold/CPU4-7", .opps = gold_opps_khz,
	  .opp_count = (uint32_t)(sizeof(gold_opps_khz) / sizeof(gold_opps_khz[0])),
	  .state = -1, .requested_khz = -1, .lmh_khz = -1, .last_state = -2,
	  .last_requested_khz = -2, .last_lmh_khz = -2 }
};

static vm_offset_t gcc_va;
static uint32_t alternate_khz;
static uint32_t poll_ms = DEFAULT_POLL_MS;
static uint32_t log_seconds = DEFAULT_LOG_SECONDS;
static uint64_t last_log;
static uint32_t samples;
static int cpufreq_enabled_value = 1;
static int cpufreq_alternate_khz_value = -1;
static int cpufreq_samples_value;
static int cpufreq_domain0_enabled_value;
static int cpufreq_domain0_per_core_dcvs_value;
static int cpufreq_domain1_enabled_value;
static int cpufreq_domain1_per_core_dcvs_value;
static int cpufreq_domain0_state_value = -1;
static int cpufreq_domain1_state_value = -1;
static int cpufreq_domain0_requested_khz_value = -1;
static int cpufreq_domain1_requested_khz_value = -1;
static int cpufreq_domain0_lmh_khz_value = -1;
static int cpufreq_domain1_lmh_khz_value = -1;
static int cpufreq_domain0_turbo_value;
static int cpufreq_domain1_turbo_value;
static int cpufreq_domain0_lut_rows_value;
static int cpufreq_domain1_lut_rows_value;
static int cpufreq_domain0_turbo_rows_value;
static int cpufreq_domain1_turbo_rows_value;
static int cpufreq_domain0_opp_mismatches_value;
static int cpufreq_domain1_opp_mismatches_value;
static int cpufreq_valid_domains_value;

SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_enabled, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_enabled_value, 0, "whether the SDM845 CPU frequency monitor is running");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_alternate_khz, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_alternate_khz_value, 0, "GPLL0 divided by two, the CPUFREQ-HW alternate source");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_samples, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_samples_value, 0, "number of CPU frequency samples taken");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_valid_domains, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_valid_domains_value, 0, "bit 0: domain 0 valid, bit 1: domain 1 valid");

SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_enabled, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_enabled_value, 0, "domain 0 CPUFREQ-HW enable bit");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_per_core_dcvs, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_per_core_dcvs_value, 0, "domain 0 per-core DCVS mode bit from DCVS_CTRL");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_state, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_state_value, 0, "domain 0 requested PERF_STATE LUT index");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_requested_khz, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_requested_khz_value, 0, "domain 0 frequency decoded from requested LUT row");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_lmh_khz, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_lmh_khz_value, 0, "domain 0 LMH current-vote frequency, not a per-core counter");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_turbo, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_turbo_value, 0, "whether the requested domain 0 LUT row is marked turbo");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_lut_rows, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_lut_rows_value, 0, "number of distinct decoded domain 0 LUT rows");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_turbo_rows, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_turbo_rows_value, 0, "number of turbo-indicator rows in domain 0 LUT");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain0_opp_mismatches, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain0_opp_mismatches_value, 0, "domain 0 non-turbo LUT rows absent from the SDM845 OPP table");

SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_enabled, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_enabled_value, 0, "domain 1 CPUFREQ-HW enable bit");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_per_core_dcvs, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_per_core_dcvs_value, 0, "domain 1 per-core DCVS mode bit from DCVS_CTRL");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_state, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_state_value, 0, "domain 1 requested PERF_STATE LUT index");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_requested_khz, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_requested_khz_value, 0, "domain 1 frequency decoded from requested LUT row");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_lmh_khz, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_lmh_khz_value, 0, "domain 1 LMH current-vote frequency, not a per-core counter");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_turbo, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_turbo_value, 0, "whether the requested domain 1 LUT row is marked turbo");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_lut_rows, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_lut_rows_value, 0, "number of distinct decoded domain 1 LUT rows");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_turbo_rows, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_turbo_rows_value, 0, "number of turbo-indicator rows in domain 1 LUT");
SYSCTL_INT(_kern_hakios, OID_AUTO, cpufreq_domain1_opp_mismatches, CTLFLAG_RD | CTLFLAG_LOCKED,
    &cpufreq_domain1_opp_mismatches_value, 0, "domain 1 non-turbo LUT rows absent from the SDM845 OPP table");

static uint32_t
read_reg(vm_offset_t base, uint32_t offset)
{
	return *(volatile uint32_t *)(base + offset);
}

/* Fabia PLL rate, from Linux clk-alpha-pll.c: XO * L + ((XO * FRAC) >> 16). */
static bool
read_alternate_clock(void)
{
	uint32_t lval, frac;
	uint64_t gpll0_hz, cpu_alt_hz;

	gcc_va = ml_io_map(GCC_PA, GCC_MAP_SIZE);
	if (gcc_va == 0) {
		say("cpufreq: GCC mapping failed; alternate-source LUT rows will be unavailable\n");
		return false;
	}
	lval = read_reg(gcc_va, GPLL0_LVAL) & 0xffu;
	frac = read_reg(gcc_va, GPLL0_FRAC) & GPLL0_FRAC_MASK;
	if (lval == 0) {
		say("cpufreq: GPLL0 L value is zero; alternate-source LUT rows will be unavailable\n");
		return false;
	}
	gpll0_hz = XO_HZ * lval + ((XO_HZ * frac) >> 16);
	cpu_alt_hz = gpll0_hz / CPU_ALT_DIV;
	if (cpu_alt_hz == 0 || cpu_alt_hz / 1000 > 0xffffffffu) {
		say("cpufreq: GPLL0 rate is outside the representable range\n");
		return false;
	}
	alternate_khz = (uint32_t)(cpu_alt_hz / 1000);
	cpufreq_alternate_khz_value = (int)alternate_khz;
	return true;
}

static uint32_t
lut_frequency_khz(uint32_t word)
{
	uint32_t source = (word >> LUT_SRC_SHIFT) & LUT_SRC_MASK;
	uint32_t lval = word & LUT_LVAL_MASK;

	/* Linux's v1 decoder: nonzero source selects XO * L; source zero selects GPLL0 / 2. */
	if (source != 0) {
		return XO_KHZ * lval;
	}
	return alternate_khz;
}

static bool
opp_contains(const struct cpufreq_domain *domain, uint32_t khz)
{
	for (uint32_t i = 0; i < domain->opp_count; i++) {
		if (domain->opps[i] == khz) {
			return true;
		}
	}
	return false;
}

/* Stage 2: read the real LUT rows and compare non-turbo frequencies with the matching OPP table. */
static void
inspect_lut(struct cpufreq_domain *domain)
{
	uint32_t previous_khz = 0;

	domain->lut_rows = 0;
	domain->turbo_rows = 0;
	domain->opp_mismatches = 0;
	for (uint32_t row = 0; row < LUT_ROWS; row++) {
		uint32_t word = read_reg(domain->va, REG_FREQ_LUT + row * LUT_STRIDE);
		uint32_t khz = lut_frequency_khz(word);
		uint32_t core_count = (word >> LUT_CORE_COUNT_SHIFT) & LUT_CORE_COUNT_MASK;
		uint32_t print_lut = 0;

		if (PE_parse_boot_argn("cpufreq_lut", &print_lut, sizeof(print_lut)) && print_lut != 0) {
			say("cpufreq: %s row=%u khz=%u cores=%u%s\n", domain->name, row,
			    khz, core_count, core_count == LUT_TURBO_IND ? " turbo" : "");
		}

		/* Match Linux's table-end rule: two consecutive identical frequencies terminate the LUT. */
		if (row != 0 && khz != 0 && previous_khz != 0 && khz == previous_khz) {
			break;
		}
		domain->lut_rows++;
		if (core_count == LUT_TURBO_IND) {
			domain->turbo_rows++;
		} else if (khz != 0 && !opp_contains(domain, khz)) {
			domain->opp_mismatches++;
		}
		if (khz != 0) {
			previous_khz = khz;
		}
	}
}

/* Stage 3: sample requested state separately from the LMH hardware current vote. */
static void
sample_domain(struct cpufreq_domain *domain)
{
	uint32_t state, word, vote, core_count, khz;

	domain->valid = 0;
	domain->state = -1;
	domain->requested_khz = -1;
	domain->requested_turbo = 0;
	domain->lmh_khz = -1;
	if (domain->va == 0 || (read_reg(domain->va, REG_ENABLE) & 1u) == 0) {
		return;
	}
	/* Match Linux's qcom_cpufreq_get_freq(): the first PERF_STATE slot in this domain.
	 * If per-core DCVS is set, the sysctl is that first slot, and the mode bit is exposed separately. */
	state = read_reg(domain->va, REG_PERF_STATE);
	if (state >= LUT_ROWS) {
		return;
	}
	word = read_reg(domain->va, REG_FREQ_LUT + state * LUT_STRIDE);
	core_count = (word >> LUT_CORE_COUNT_SHIFT) & LUT_CORE_COUNT_MASK;
	khz = lut_frequency_khz(word);
	if (khz == 0) {
		return;
	}
	vote = read_reg(domain->va, REG_CURRENT_VOTE) & 0x3ffu;
	domain->state = (int)state;
	domain->requested_khz = (int)khz;
	domain->requested_turbo = (core_count == LUT_TURBO_IND);
	/* Linux's qcom_lmh_get_throttle_freq(): current_vote[9:0] * XO. */
	domain->lmh_khz = (int)(vote * XO_KHZ);
	domain->valid = 1;
}

static void
publish_sysctls(void)
{
	cpufreq_domain0_enabled_value = (int)domains[0].enabled;
	cpufreq_domain1_enabled_value = (int)domains[1].enabled;
	cpufreq_domain0_per_core_dcvs_value = (int)domains[0].per_core_dcvs;
	cpufreq_domain1_per_core_dcvs_value = (int)domains[1].per_core_dcvs;
	cpufreq_domain0_state_value = domains[0].state;
	cpufreq_domain1_state_value = domains[1].state;
	cpufreq_domain0_requested_khz_value = domains[0].requested_khz;
	cpufreq_domain1_requested_khz_value = domains[1].requested_khz;
	cpufreq_domain0_lmh_khz_value = domains[0].lmh_khz;
	cpufreq_domain1_lmh_khz_value = domains[1].lmh_khz;
	cpufreq_domain0_turbo_value = domains[0].requested_turbo;
	cpufreq_domain1_turbo_value = domains[1].requested_turbo;
	cpufreq_domain0_lut_rows_value = (int)domains[0].lut_rows;
	cpufreq_domain1_lut_rows_value = (int)domains[1].lut_rows;
	cpufreq_domain0_turbo_rows_value = (int)domains[0].turbo_rows;
	cpufreq_domain1_turbo_rows_value = (int)domains[1].turbo_rows;
	cpufreq_domain0_opp_mismatches_value = (int)domains[0].opp_mismatches;
	cpufreq_domain1_opp_mismatches_value = (int)domains[1].opp_mismatches;
	cpufreq_valid_domains_value = (domains[0].valid ? 1 : 0) | (domains[1].valid ? 2 : 0);
	cpufreq_samples_value = (int)samples;
}

static void
report(bool periodic)
{
	bool changed = false;
	for (unsigned i = 0; i < 2; i++) {
		struct cpufreq_domain *d = &domains[i];
		if (d->state != d->last_state || d->requested_khz != d->last_requested_khz || d->lmh_khz != d->last_lmh_khz) {
			changed = true;
		}
	}
	if (!changed && !periodic) {
		return;
	}
	say("cpufreq: d0 %s row=%d request=%d kHz%s LMH=%d kHz; d1 %s row=%d request=%d kHz%s LMH=%d kHz\n",
	    domains[0].valid ? "valid" : "invalid", domains[0].state, domains[0].requested_khz,
	    domains[0].requested_turbo ? " turbo" : "", domains[0].lmh_khz,
	    domains[1].valid ? "valid" : "invalid", domains[1].state, domains[1].requested_khz,
	    domains[1].requested_turbo ? " turbo" : "", domains[1].lmh_khz);
	for (unsigned i = 0; i < 2; i++) {
		domains[i].last_state = domains[i].state;
		domains[i].last_requested_khz = domains[i].requested_khz;
		domains[i].last_lmh_khz = domains[i].lmh_khz;
	}
}

static thread_call_t cpufreq_call;

static void
cpufreq_tick(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	uint64_t deadline, now, elapsed;
	bool periodic = false;

	for (unsigned i = 0; i < 2; i++) {
		sample_domain(&domains[i]);
	}
	if (samples < 0x7fffffffu) {
		samples++;
	}
	publish_sysctls();
	if (log_seconds != 0) {
		now = mach_absolute_time();
		if (last_log == 0) {
			periodic = true;
		} else {
			absolutetime_to_nanoseconds(now - last_log, &elapsed);
			periodic = elapsed >= (uint64_t)log_seconds * NSEC_PER_SEC;
		}
		if (periodic) {
			last_log = now;
		}
	}
	report(periodic);
	clock_interval_to_deadline(poll_ms, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(cpufreq_call, deadline);
}

/* Stage 1: map only the SDM845 v1 domains and verify their enable bits. */
static bool
map_domains(void)
{
	const vm_offset_t physical[2] = { DOMAIN0_PA, DOMAIN1_PA };
	unsigned enabled = 0;

	for (unsigned i = 0; i < 2; i++) {
		domains[i].va = ml_io_map(physical[i], DOMAIN_SIZE);
		if (domains[i].va == 0) {
			say("cpufreq: %s mapping failed at %#lx\n", domains[i].name, (unsigned long)physical[i]);
			continue;
		}
		domains[i].enabled = read_reg(domains[i].va, REG_ENABLE) & 1u;
		domains[i].per_core_dcvs = read_reg(domains[i].va, REG_DCVS_CTRL) & 1u;
		if (domains[i].enabled) {
			enabled++;
		}
		say("cpufreq: stage 1/4: %s at %#lx, enable=%u, per-core-DCVS=%u\n", domains[i].name,
		    (unsigned long)physical[i], domains[i].enabled, domains[i].per_core_dcvs);
	}
	return enabled != 0;
}

/* Stage 2: derive GPLL0/2, decode both LUTs and cross-check their normal rows against DTS OPPs. */
static void
validate_tables(void)
{
	(void)read_alternate_clock();
	for (unsigned i = 0; i < 2; i++) {
		if (domains[i].va == 0 || !domains[i].enabled) {
			continue;
		}
		inspect_lut(&domains[i]);
		say("cpufreq: stage 2/4: %s, %u distinct rows, %u turbo rows, %u OPP mismatches (DTS has %u normal OPPs)\n",
		    domains[i].name, domains[i].lut_rows, domains[i].turbo_rows, domains[i].opp_mismatches,
		    domains[i].opp_count);
	}
	if (cpufreq_alternate_khz_value >= 0) {
		say("cpufreq: alternate source GPLL0/2=%u kHz\n", alternate_khz);
	}
}

/* Built-in means on by default. sdm845_cpufreq=0 is the explicit opt-out. */
void
hakios_enchilada_cpufreq_monitor_init(void)
{
	uint32_t value;
	const struct hakios_board *board = hakios_board();
	/* enchilada_cpu=1 is sdm845_cpufreq=1 with the booted log cadence below;
	 * an explicit sdm845_cpufreq= (including 0 = off) always wins. */
	if (!board || !board->name || strcmp(board->name, "enchilada") != 0) return;
	if (PE_parse_boot_argn("sdm845_cpufreq", &value, sizeof(value))) {
		if (value == 0) return;
	} else if (enchilada_switch_on("enchilada_cpu")) {
		value = 1;
	} else {
		return;
	}

	cpufreq_enabled_value = 1;
	if (PE_parse_boot_argn("sdm845_cpufreq", &value, sizeof(value)) && value == 0) {
		cpufreq_enabled_value = 0;
		say("cpufreq: disabled by sdm845_cpufreq=0\n");
		return;
	}
	if (PE_parse_boot_argn("cpufreq_poll", &value, sizeof(value))) {
		if (value >= MIN_POLL_MS && value <= MAX_POLL_MS) {
			poll_ms = value;
		} else {
			say("cpufreq: ignoring cpufreq_poll=%u, valid range is %u..%u ms\n", value,
			    MIN_POLL_MS, MAX_POLL_MS);
		}
	}
	if (PE_parse_boot_argn("cpufreq_log", &value, sizeof(value))) {
		if (value <= MAX_LOG_SECONDS) {
			log_seconds = value;
		} else {
			say("cpufreq: ignoring cpufreq_log=%u, valid range is 0..%u seconds\n", value,
			    MAX_LOG_SECONDS);
		}
	} else if (enchilada_switch_on("enchilada_cpu")) {
		log_seconds = 15;       /* the booted enchilada cadence */
	}

	say("cpufreq: SDM845 CPUFREQ-HW v1, read-only monitor, poll=%u ms, log=%u s\n", poll_ms, log_seconds);
	if (!map_domains()) {
		cpufreq_enabled_value = 0;
		say("cpufreq: neither CPU frequency domain is enabled; monitor not started\n");
		return;
	}
	validate_tables();

	/* Stage 3: first live read, requested state and LMH vote kept separate. */
	for (unsigned i = 0; i < 2; i++) {
		sample_domain(&domains[i]);
	}
	if (samples < 0x7fffffffu) {
		samples++;
	}
	publish_sysctls();
	say("cpufreq: stage 3/4: initial live sample, valid-domain mask=%d\n", cpufreq_valid_domains_value);

	/* Stage 4: read-only sysctls plus change-triggered and periodic logs. */
	say("cpufreq: stage 4/4: kern.hakios.cpufreq_domain{0,1}_{state,requested_khz,lmh_khz}; no registers are written\n");
	report(true);
	last_log = mach_absolute_time();
	cpufreq_call = thread_call_allocate(cpufreq_tick, NULL);
	if (cpufreq_call == NULL) {
		say("cpufreq: could not allocate polling call; initial sysctls remain available\n");
		return;
	}
	uint64_t deadline;
	clock_interval_to_deadline(poll_ms, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(cpufreq_call, deadline);
}
/* Started by the board driver list when explicitly requested. */
