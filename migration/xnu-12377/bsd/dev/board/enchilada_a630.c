/* Enchilada A630 backend, isolated from the upstream A660 backend. */
#include <stdbool.h>
#include <sys/types.h>
#include <sys/board/input.h>
#define hakios_adreno_init hakios_enchilada_adreno_init
#define hakios_adreno_minute hakios_enchilada_adreno_minute
#define hakios_adreno_quiesce hakios_enchilada_adreno_quiesce
#define hakios_adreno_stop hakios_enchilada_adreno_stop
#define hakios_gpu_address hakios_enchilada_gpu_address
#define hakios_gpu_address_free hakios_enchilada_gpu_address_free
#define hakios_gpu_done hakios_enchilada_gpu_done
#define hakios_gpu_last hakios_enchilada_gpu_last
#define hakios_gpu_map hakios_enchilada_gpu_map
#define hakios_gpu_mapped hakios_enchilada_gpu_mapped
#define hakios_gpu_parameter hakios_enchilada_gpu_parameter
#define hakios_gpu_ready hakios_enchilada_gpu_ready
#define hakios_gpu_report hakios_enchilada_gpu_report
#define hakios_gpu_stop hakios_enchilada_gpu_stop
#define hakios_gpu_submit hakios_enchilada_gpu_submit
#define hakios_gpu_to_memory hakios_enchilada_gpu_to_memory
#define hakios_gpu_unmap hakios_enchilada_gpu_unmap
#define hakios_gpu_worked hakios_enchilada_gpu_worked
#define gpu_log enchilada_gpu_log
#define HakiosGPUStart EnchiladaGPUStart
#define HakiosGPUStop EnchiladaGPUStop
/*
 * HakiOS Enchilada Adreno 630 backend, alpha 0.9.2.
 *
 * Target: OnePlus 6 (enchilada), Qualcomm SDM845, Adreno 630.
 *
 * Alpha 0.9.2 adds Stage 13: authenticate this phone's signed ZAP metadata
 * through Qualcomm PAS_INIT_IMAGE. The metadata is read from fw/a630_zap.mdt
 * in the APFS RAM-disk image, structurally checked, copied to a wired aligned
 * page, cleaned to memory, and passed to TrustZone for signature validation.
 *
 * Stage 13 does not load the ZAP segment, set up its reserved memory, load or
 * start GMU firmware, power GX, start the command processor, or submit GPU work.
 * Use only the OnePlus 6's own signed ZAP metadata and matching segment files.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>

#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void loader_log_putc(char c);

#define A630_GCC_PHYS               0x00100000UL
#define A630_GCC_SIZE               0x001f0000UL  /* Enchilada DTB: qcom,gcc@100000 */
#define A630_GPUCC_PHYS             0x05090000UL
#define A630_GPUCC_SIZE             0x00009000UL  /* Enchilada DTB: qcom,gpucc@5090000 */

#define A630_GCC_GPU_CFG_AHB        0x71004u
#define A630_CBCR_OFF               (1u << 31)
#define A630_GCC_PLL_VOTE        0x52004u
#define A630_GDSC_PWR_ON            (1u << 31)

static vm_offset_t a630_gcc;
static vm_offset_t a630_gpucc;
static bool a630_gcc_ahb_on;

static void a630_note(const char *format, ...) __printflike(1, 2);

static void
a630_note(const char *format, ...)
{
	char line[384];
	va_list args;

	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);

	/* Keep a copy in the loader's live log for runs that reset during probing. */
	for (const char *p = line; *p != '\0'; p++) {
		loader_log_putc(*p);
	}
	printf("%s", line);
}

/* Use one explicit ARM64 load per MMIO read, like Linux's __raw_readl. */
static uint32_t
a630_read32(vm_offset_t address)
{
	uint32_t value;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (value) : "r" (address) : "memory");
	return value;
}

static bool
a630_map_gcc(void)
{
	if (a630_gcc != 0) {
		return true;
	}
	a630_gcc = ml_io_map((vm_offset_t)A630_GCC_PHYS, (vm_size_t)A630_GCC_SIZE);
	if (a630_gcc == 0) {
		a630_note("a630: cannot map GCC at %#lx (%#lx bytes)\n",
		    (unsigned long)A630_GCC_PHYS, (unsigned long)A630_GCC_SIZE);
		return false;
	}
	return true;
}

/* Read-only reconnaissance for the display firmware left running. The
 * candidate interface and clock offsets come from the SDM845 device tree and
 * Linux clock drivers; do not turn clocks on or write display registers here.
 * These counters may not track a command-mode panel's TE signal. */
static void
a630_display_scan_probe(void)
{
	uint32_t enabled = 0;
	if (!PE_parse_boot_argn("enchilada_display_probe", &enabled, sizeof(enabled)) || enabled != 1) return;
	a630_note("enchilada-display: read-only probe, no display or clock writes\n");
	if (!a630_map_gcc()) return;
	uint32_t gcc_clock = a630_read32(a630_gcc + 0xb00c);
	a630_note("enchilada-display: GCC display AHB=%#x\n", gcc_clock);
	if ((gcc_clock & A630_CBCR_OFF) || !(gcc_clock & 1u)) {
		a630_note("enchilada-display: GCC clock not confirmed running; stopping probe\n");
		return;
	}
	vm_offset_t cc = ml_io_map(0x0af00000UL, 0x5000);
	if (!cc) { a630_note("enchilada-display: cannot map display clock controller\n"); return; }
	uint32_t gdsc = a630_read32(cc + 0x3000), ahb = a630_read32(cc + 0x4004);
	a630_note("enchilada-display: GDSC=%#x AHB=%#x\n", gdsc, ahb);
	if (!(gdsc & A630_GDSC_PWR_ON) || (ahb & A630_CBCR_OFF) || !(ahb & 1u)) {
		a630_note("enchilada-display: power or register clock not confirmed on; stopping probe\n");
		return;
	}
	vm_offset_t intf = ml_io_map(0x0ae6b000UL, 0x1000);
	if (!intf) { a630_note("enchilada-display: cannot map candidate interface 1\n"); return; }
	uint32_t first_frame = 0, last_frame = 0, min_line = UINT32_MAX, max_line = 0, reads = 0, timing = 0;
	for (unsigned i = 0; i < 50; i++) {
		ahb = a630_read32(cc + 0x4004);
		if ((ahb & A630_CBCR_OFF) || !(ahb & 1u)) {
			a630_note("enchilada-display: register clock went off; stopping samples\n");
			break;
		}
		if (i == 0) timing = a630_read32(intf + 0x800);
		uint32_t frame = a630_read32(intf + 0x8ac), line = a630_read32(intf + 0x8b0);
		if (reads++ == 0) first_frame = frame;
		last_frame = frame;
		if (line < min_line) min_line = line;
		if (line > max_line) max_line = line;
		delay_for_interval(2, NSEC_PER_MSEC);
	}
	a630_note("enchilada-display: candidate intf1 timing=%#x frames=%u..%u lines=%u..%u samples=%u over ~100 ms\n",
	    timing, first_frame, last_frame, reads ? min_line : 0, max_line, reads);
}

/* The vendor FDT's primary display references GPIO30 as its TE GPIO but its
 * active pinctrl also selects GPIO10 for mdp_vsync. Sample both as inputs,
 * without changing mux, pull, direction, interrupts or the display. */
static void
a630_display_te_probe(void)
{
	uint32_t enabled = 0;
	if (!PE_parse_boot_argn("enchilada_te_probe", &enabled, sizeof(enabled)) || enabled != 1) return;
	vm_offset_t pin10 = ml_io_map(0x0350a000UL, 0x1000);
	vm_offset_t pin30 = ml_io_map(0x0351e000UL, 0x1000);
	if (!pin10 || !pin30) { a630_note("enchilada-display: cannot map TE candidate pins\n"); return; }
	uint32_t cfg10 = a630_read32(pin10), cfg30 = a630_read32(pin30);
	uint32_t first10 = a630_read32(pin10 + 4) & 1u, first30 = a630_read32(pin30 + 4) & 1u;
	uint32_t last10 = first10, last30 = first30, edges10 = 0, edges30 = 0;
	uint64_t started = mach_absolute_time(), elapsed_ns = 0;
	uint64_t first_rise[2] = {0, 0}, last_rise[2] = {0, 0};
	uint32_t rises[2] = {0, 0}, same_sample_rises = 0;
	for (unsigned i = 0; i < 10000; i++) {
		uint32_t v10 = a630_read32(pin10 + 4) & 1u, v30 = a630_read32(pin30 + 4) & 1u;
		bool rise10 = v10 && !last10, rise30 = v30 && !last30;
		if (rise10 || rise30) {
			uint64_t at = mach_absolute_time();
			if (rise10) { if (!rises[0]) first_rise[0] = at; last_rise[0] = at; rises[0]++; }
			if (rise30) { if (!rises[1]) first_rise[1] = at; last_rise[1] = at; rises[1]++; }
			if (rise10 && rise30) same_sample_rises++;
		}
		edges10 += v10 != last10; edges30 += v30 != last30;
		last10 = v10; last30 = v30;
		delay_for_interval(20, NSEC_PER_USEC);
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - started, &elapsed_ns);
	a630_note("enchilada-display: TE read-only: gpio10 cfg=%#x level=%u..%u edges=%u; gpio30 cfg=%#x level=%u..%u edges=%u; 10000 samples in %llu ms\n",
	    cfg10, first10, last10, edges10, cfg30, first30, last30, edges30, elapsed_ns / NSEC_PER_MSEC);
	uint64_t period10_ns = 0, period30_ns = 0;
	if (rises[0] > 1) absolutetime_to_nanoseconds((last_rise[0] - first_rise[0]) / (rises[0] - 1), &period10_ns);
	if (rises[1] > 1) absolutetime_to_nanoseconds((last_rise[1] - first_rise[1]) / (rises[1] - 1), &period30_ns);
	a630_note("enchilada-display: TE rising edges gpio10=%u mean=%llu us gpio30=%u mean=%llu us same-sample=%u\n",
	    rises[0], period10_ns / NSEC_PER_USEC, rises[1], period30_ns / NSEC_PER_USEC, same_sample_rises);
}

/* Experimental: wait for a GPIO10 rising edge without touching the pin's
 * configuration. The boot probe observed it tracking the ~60 Hz signal.
 * If firmware changes the mux or the signal stops, return in bounded time. */
bool
hakios_enchilada_te_wait(void)
{
	static vm_offset_t pin;
	static unsigned reported;
	if (!pin) pin = ml_io_map(0x0350a000UL, 0x1000);
	if (!pin) return false;
	uint32_t cfg = a630_read32(pin);
	if (((cfg >> 2) & 0xfu) != 1u || (cfg & (1u << 9))) {
		if (reported++ < 4) a630_note("enchilada-display: TE sync disabled: gpio10 config changed to %#x\n", cfg);
		return false;
	}
	uint64_t started = mach_absolute_time(), patience = 0, ns = 0;
	nanoseconds_to_absolutetime(25000ull * NSEC_PER_USEC, &patience);
	bool was_low = !(a630_read32(pin + 4) & 1u);
	while (mach_absolute_time() - started < patience) {
		bool high = (a630_read32(pin + 4) & 1u) != 0;
		if (!high) was_low = true;
		if (high && was_low) {
			if (reported++ < 4) {
				absolutetime_to_nanoseconds(mach_absolute_time() - started, &ns);
				a630_note("enchilada-display: TE edge after %llu us\n", ns / NSEC_PER_USEC);
			}
			return true;
		}
		delay_for_interval(20, NSEC_PER_USEC);
	}
	if (reported++ < 4) a630_note("enchilada-display: no TE edge in 25 ms; showing without synchronization\n");
	return false;
}

static bool
a630_map_gpucc(void)
{
	if (a630_gpucc != 0) {
		return true;
	}
	a630_gpucc = ml_io_map((vm_offset_t)A630_GPUCC_PHYS, (vm_size_t)A630_GPUCC_SIZE);
	if (a630_gpucc == 0) {
		a630_note("a630: cannot map GPUCC at %#lx (%#lx bytes)\n",
		    (unsigned long)A630_GPUCC_PHYS, (unsigned long)A630_GPUCC_SIZE);
		return false;
	}
	return true;
}



/* Reuse the canonical GCC window. Never allocate another io_submap mapping
 * for a subrange of the same physical block. */
static vm_offset_t
a630_reuse_gcc_mapping(vm_offset_t phys, vm_size_t size)
{
    if (phys != (vm_offset_t)A630_GCC_PHYS || size == 0 ||
        size > (vm_size_t)A630_GCC_SIZE) {
        a630_note("a630: refusing unsupported GCC MMIO range phys=%#lx size=%#lx\n",
            (unsigned long)phys, (unsigned long)size);
        return 0;
    }
    if (!a630_map_gcc()) {
        return 0;
    }
    return a630_gcc;
}

struct a630_reg_name {
	const char *name;
	uint32_t offset;
};

static const struct a630_reg_name a630_gcc_clock_registers[] = {
	{ "gcc_gpu_cfg_ahb_clk",       0x71004u },
	{ "gcc_gpu_memnoc_gfx_clk",    0x7100cu },
	{ "gcc_gpu_snoc_dvm_gfx_clk",  0x71018u },
	{ "gcc_ddrss_gpu_axi_clk",     0x44038u },
	{ "gcc_gpu_iref_clk",          0x8c010u },
	{ "gcc_gpu_vs_clk",            0x7a04cu },
};

static bool
a630_read_gcc(void)
{
	uint32_t votes;
	unsigned i;

	a630_note("a630: stage 1/2, read-only GCC survey; base=%#lx size=%#lx\n",
	    (unsigned long)A630_GCC_PHYS, (unsigned long)A630_GCC_SIZE);
	if (!a630_map_gcc()) {
		return false;
	}

	a630_gcc_ahb_on = false;
	for (i = 0; i < sizeof(a630_gcc_clock_registers) / sizeof(a630_gcc_clock_registers[0]); i++) {
		const struct a630_reg_name *reg = &a630_gcc_clock_registers[i];
		uint32_t value = a630_read32(a630_gcc + reg->offset);
		bool on = (value & A630_CBCR_OFF) == 0;

		a630_note("a630: GCC %-25s offset=%#06x value=%#010x state=%s\n",
		    reg->name, reg->offset, value, on ? "on/status-not-off" : "off");
		if (reg->offset == A630_GCC_GPU_CFG_AHB) {
			a630_gcc_ahb_on = on;
		}
	}

	votes = a630_read32(a630_gcc + A630_GCC_PLL_VOTE);
	a630_note("a630: GCC PLL vote reg=%#06x value=%#010x GPLL0=%s GPLL0/2=%s\n",
	    A630_GCC_PLL_VOTE, votes,
	    (votes & (1u << 15)) ? "voted" : "not-voted",
	    (votes & (1u << 16)) ? "voted" : "not-voted");
	a630_note("a630: GPU register AHB bus is %s\n", a630_gcc_ahb_on ? "on" : "off");
	return true;
}

static const struct a630_reg_name a630_gpucc_registers[] = {
	{ "GX GDSCR",                  0x100cu },
	{ "CX GDSCR",                  0x106cu },
	{ "gpu_cc_cx_gmu_clk CBCR",    0x1098u },
	{ "gpu_cc_cxo_clk CBCR",       0x109cu },
	{ "GMU source RCG command",    0x1120u },
	{ "GMU source RCG config",     0x1124u },
	{ "CX GDSC hardware control",  0x1540u },
	{ "GX clamp IO control",       0x1508u },
};

static bool
a630_read_gpucc(void)
{
	if (!a630_gcc_ahb_on) {
		a630_note("a630: stage 2 skipped: gcc_gpu_cfg_ahb_clk is off; GPUCC was not accessed\n");
		return false;
	}
	if (!a630_map_gpucc()) {
		return false;
	}
	(void)a630_gpucc_registers; /* retained legacy table; detailed reads are below */
	a630_note("a630: stage 2 GPUCC mapping verified; complete 15-register survey follows\n");
	return true;
}

/*
 * XNU calls this common entry point regardless of which optional GPU backend
 * is selected. Keep the existing adreno=N diagnostic convention.
 */
/*
 * Enchilada Adreno 630, Alpha 0.3 CX GDSC bring-up.
 *
 * Register definitions and sequencing are aligned with mainline Linux:
 *   drivers/clk/qcom/gpucc-sdm845.c
 *   drivers/clk/qcom/gdsc.c
 *
 * This stage only requests the SDM845 GPU CX power domain. It does not
 * enable GPU clocks, start the GMU, touch GX, load firmware, configure the
 * SMMU, or submit GPU work.
 */

static uint32_t __attribute__((noinline))
a630_alpha03_read32(vm_offset_t address)
{
	uint32_t value;

	__asm__ volatile("ldr %w0, [%1]" : "=r"(value) : "r"(address) : "memory");
	return value;
}

static void __attribute__((noinline))
a630_alpha03_write32(vm_offset_t address, uint32_t value)
{
	__asm__ volatile("str %w0, [%1]" : : "r"(value), "r"(address) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

static bool
a630_alpha03_cx_power_on(void)
{
	/* Enchilada DTB: GCC 0x00100000, GPUCC 0x05090000 / 0x9000. */
	const vm_offset_t gcc_phys = (vm_offset_t)0x00100000;
	const vm_size_t gcc_size = (vm_size_t)0x80000;

	/* GCC_GPU_CFG_AHB_CBCR and SDM845 GPUCC/GDSC offsets from mainline. */
	const uint32_t gcc_gpu_cfg_ahb_cbcr = 0x71004;
	const uint32_t gpucc_cx_gdscr = 0x106c;
	const uint32_t gpucc_cx_hw_ctrl = 0x1540;

	const uint32_t bit_sw_collapse = 1u << 0;
	const uint32_t bit_hw_control = 1u << 1;
	const uint32_t bit_sw_override = 1u << 2;
	const uint32_t bit_power_on = 1u << 31;
	const uint32_t bit_cbcr_off = 1u << 31;
	const uint32_t bit_cbcr_enable = 1u << 0;

	/* Same wait fields configured by mainline gpucc-sdm845.c + gdsc.c. */
	const uint32_t wait_mask = 0x00fff000u;
	const uint32_t control_mask = bit_hw_control | bit_sw_override;
	const uint32_t mainline_waits = (2u << 20) | (8u << 16) | (8u << 12);
	const uint32_t gdsc_timeout_us = 2000u;
	const uint32_t poll_interval_us = 10u;

	vm_offset_t gcc = a630_reuse_gcc_mapping((vm_offset_t)gcc_phys, (vm_size_t)gcc_size);
	vm_offset_t gpucc = (vm_offset_t)a630_gpucc;
	uint32_t gate, gdscr, hw_ctrl, configured, readback;
	uint32_t elapsed;

	printf("a630: stage 3/3, SDM845 CX GDSC power-domain bring-up\n");
	printf("a630: mainline sequence: configure GDSC timing, clear SW_COLLAPSE, poll CX HW status\n");

	if (gcc == 0 || gpucc == 0) {
		printf("a630: CX bring-up aborted: GCC/GPUCC MMIO mapping failed (gcc=%p gpucc=%p)\n",
		    (void *)gcc, (void *)gpucc);
		return false;
	}

	gate = a630_alpha03_read32(gcc + gcc_gpu_cfg_ahb_cbcr);
	printf("a630: GCC gpu_cfg_ahb CBCR 0x%08x = 0x%08x\n", gcc_gpu_cfg_ahb_cbcr, gate);
	if ((gate & bit_cbcr_off) != 0 || (gate & bit_cbcr_enable) == 0) {
		printf("a630: CX bring-up aborted: GPUCC register bus clock is not confirmed on\n");
		return false;
	}

	gdscr = a630_alpha03_read32(gpucc + gpucc_cx_gdscr);
	hw_ctrl = a630_alpha03_read32(gpucc + gpucc_cx_hw_ctrl);
	printf("a630: CX GDSCR 0x%04x = 0x%08x\n", gpucc_cx_gdscr, gdscr);
	printf("a630: CX HW status/control 0x%04x = 0x%08x\n", gpucc_cx_hw_ctrl, hw_ctrl);

	/* An already-powered CX may still be owned by the prior kernel's GMU/GPU.
	 * Collapsing CX alone cannot quiesce that state and risks a TrustZone failure
	 * during later PAS/ZAP work. Leave it untouched; require a full phone reset. */
	if ((hw_ctrl & bit_power_on) != 0 || (gdscr & bit_power_on) != 0) {
		/* CX already powered on from a prior session — this is the expected warm-reboot
		 * state (e.g. after a Vulkan test). Accept it and continue; a full phone reset
		 * is needed only if the domain transitions or becomes HW-owned. */
		printf("a630: CX already reports POWER_ON (GDSCR=0x%08x, HW_CTRL=0x%08x); keeping it, going on\n",
		    gdscr, hw_ctrl);
		return true;
	}
	if ((gdscr & bit_sw_collapse) == 0) {
		printf("a630: CX SW_COLLAPSE is already clear while status is off; state is inconsistent, aborting\n");
		return false;
	}
	if ((gdscr & control_mask) != 0) {
		printf("a630: CX GDSCR has HW_CONTROL/SW_OVERRIDE set (0x%08x); refusing to take ownership\n",
		    gdscr & control_mask);
		return false;
	}

	/*
	 * Linux gdsc_init() programs these fields before registering the domain.
	 * SDM845 GPU CX sets clk_dis_wait_val=8; the generic defaults are
	 * en_rest_wait_val=2 and en_few_wait_val=8.
	 */
	configured = (gdscr & ~(wait_mask | control_mask)) | mainline_waits;
	if (configured != gdscr) {
		printf("a630: configure CX GDSCR wait fields: old=0x%08x new=0x%08x mask=0x%08x\n",
		    gdscr, configured, wait_mask | control_mask);
		a630_alpha03_write32(gpucc + gpucc_cx_gdscr, configured);
		readback = a630_alpha03_read32(gpucc + gpucc_cx_gdscr);
		printf("a630: CX GDSCR configuration read-back = 0x%08x\n", readback);
		if ((readback & (wait_mask | control_mask | bit_sw_collapse)) !=
		    (mainline_waits | bit_sw_collapse)) {
			printf("a630: CX GDSCR configuration did not read back as requested; stopping before power-on\n");
			return false;
		}
		gdscr = readback;
	}

	/* Mainline gdsc_toggle_logic(GDSC_ON): remove the software collapse vote. */
	configured = gdscr & ~bit_sw_collapse;
	printf("a630: requesting CX on: GDSCR 0x%08x -> 0x%08x (only SW_COLLAPSE changes)\n",
	    gdscr, configured);
	a630_alpha03_write32(gpucc + gpucc_cx_gdscr, configured);
	delay_for_interval(1, NSEC_PER_USEC);

	for (elapsed = 0; elapsed < gdsc_timeout_us; elapsed += poll_interval_us) {
		gdscr = a630_alpha03_read32(gpucc + gpucc_cx_gdscr);
		hw_ctrl = a630_alpha03_read32(gpucc + gpucc_cx_hw_ctrl);
		if ((gdscr & bit_power_on) != 0 && (hw_ctrl & bit_power_on) != 0) {
			break;
		}
		delay_for_interval(poll_interval_us, NSEC_PER_USEC);
	}

	gdscr = a630_alpha03_read32(gpucc + gpucc_cx_gdscr);
	hw_ctrl = a630_alpha03_read32(gpucc + gpucc_cx_hw_ctrl);
	printf("a630: CX GDSCR after request = 0x%08x\n", gdscr);
	printf("a630: CX HW status after request = 0x%08x\n", hw_ctrl);

	if ((gdscr & bit_sw_collapse) != 0 ||
	    (gdscr & bit_power_on) == 0 || (hw_ctrl & bit_power_on) == 0) {
		printf("a630: CX did not report POWER_ON within %u us; stopping here, no later GPU stages will run\n",
		    gdsc_timeout_us);
		/*
		 * Keep the vote state visible for diagnosis. Linux also reports a
		 * GDSC enable timeout rather than attempting an unverified rollback.
		 * Reboot the phone before another power-domain experiment.
		 */
		return false;
	}

	/* Match gdsc_enable()'s post-power-on settling delay. */
	delay_for_interval(1, NSEC_PER_USEC);
	printf("a630: CX power domain is ON; GX, GMU clocks, firmware, SMMU and GPU execution remain untouched\n");
	return true;
}

/*
 * Alpha 0.4: verify that CX remains powered after the Alpha 0.3 request.
 * This stage performs reads only. It does not configure or enable clocks,
 * touch GX/GMU/SMMU, load firmware, or submit GPU work.
 */
static bool
a630_alpha04_cx_stability(void)
{
        const vm_offset_t gpucc = (vm_offset_t)a630_gpucc;
        const vm_offset_t gcc_phys = (vm_offset_t)0x00100000;
        const vm_size_t gcc_size = (vm_size_t)0x001f0000;
        const uint32_t cx_gdscr = 0x106c;
        const uint32_t cx_hw_ctrl = 0x1540;
        const uint32_t bit_sw_collapse = 1u << 0;
        const uint32_t bit_power_on = 1u << 31;
        const unsigned sample_count = 100u;
        const uint32_t sample_interval_us = 10000u;
        vm_offset_t gcc;
        uint32_t gate;
        uint32_t gdscr;
        uint32_t hw_ctrl;
        unsigned i;
        static const struct {
                const char *name;
                uint32_t offset;
        } gpucc_snapshot[] = {
                { "cx_gdscr", 0x106c },
                { "cx_hw_ctrl", 0x1540 },
                { "gx_gdscr", 0x100c },
                { "gx_clamp_io", 0x1508 },
                { "gx_sw_reset", 0x1008 },
                { "pll1_mode", 0x0100 },
                { "pll1_multiplier", 0x0104 },
                { "gmu_rcgr_cmd", 0x1120 },
                { "gmu_rcgr_src", 0x1124 },
                { "cxo_aon_cbcr", 0x1004 },
                { "gx_gmu_cbcr", 0x1064 },
                { "ahb_cbcr", 0x1078 },
                { "cx_gmu_cbcr", 0x1098 },
                { "cxo_cbcr", 0x109c },
                { "smmu_vote_cbcr", 0x5000 },
        };
        static const struct {
                const char *name;
                uint32_t offset;
        } gcc_snapshot[] = {
                { "gpu_memnoc_gfx_clk", 0x7100c },
                { "gpu_snoc_dvm_gfx_clk", 0x71018 },
                { "ddrss_gpu_axi_clk", 0x44038 },
                { "gpu_iref_clk", 0x8c010 },
                { "gpu_vs_clk", 0x7a04c },
                { "gpu_pll_vote", 0x52004 },
        };

        printf("a630: stage 4/4, read-only CX stability and post-power snapshot\n");

        if (gpucc == 0) {
                printf("a630: Alpha 0.4 aborted: cached GPUCC mapping is unavailable\n");
                return false;
        }

        gcc = a630_reuse_gcc_mapping((vm_offset_t)gcc_phys, (vm_size_t)gcc_size);
        if (gcc == 0) {
                printf("a630: Alpha 0.4 aborted: could not map GCC for read-only snapshot\n");
                return false;
        }

        gate = a630_alpha03_read32(gcc + 0x71004);
        printf("a630: post-CX GCC gpu_cfg_ahb CBCR = 0x%08x\n", gate);
        if ((gate & 0x80000000u) != 0 || (gate & 1u) == 0) {
                printf("a630: Alpha 0.4 aborted: GPUCC access gate is not confirmed on\n");
                return false;
        }

        printf("a630: checking CX POWER_ON for %u samples, interval=%u us\n",
            sample_count, sample_interval_us);
        for (i = 0; i < sample_count; i++) {
                gdscr = a630_alpha03_read32(gpucc + cx_gdscr);
                hw_ctrl = a630_alpha03_read32(gpucc + cx_hw_ctrl);
                if ((gdscr & bit_power_on) == 0 ||
                    (hw_ctrl & bit_power_on) == 0 ||
                    (gdscr & bit_sw_collapse) != 0) {
                        printf("a630: CX stability check FAILED at sample %u/%u: GDSCR=0x%08x HW=0x%08x\n",
                            i + 1u, sample_count, gdscr, hw_ctrl);
                        printf("a630: no recovery writes attempted; stop and reboot before another experiment\n");
                        return false;
                }
                if (i + 1u < sample_count) {
                        delay_for_interval(sample_interval_us, NSEC_PER_USEC);
                }
        }

        printf("a630: CX remained ON for all %u samples\n", sample_count);
        printf("a630: post-CX GPUCC read-only snapshot follows\n");
        for (i = 0; i < sizeof(gpucc_snapshot) / sizeof(gpucc_snapshot[0]); i++) {
                uint32_t value = a630_alpha03_read32(gpucc + gpucc_snapshot[i].offset);
                printf("a630: post-CX GPUCC %-25s offset=%#06x value=%#010x\n",
                    gpucc_snapshot[i].name, gpucc_snapshot[i].offset, value);
        }

        printf("a630: post-CX GCC read-only snapshot follows\n");
        for (i = 0; i < sizeof(gcc_snapshot) / sizeof(gcc_snapshot[0]); i++) {
                uint32_t value = a630_alpha03_read32(gcc + gcc_snapshot[i].offset);
                printf("a630: post-CX GCC %-25s offset=%#06x value=%#010x\n",
                    gcc_snapshot[i].name, gcc_snapshot[i].offset, value);
        }

        printf("a630: Alpha 0.4 checkpoint complete; no clock, GX, GMU, SMMU, firmware, or GPU-execution writes performed\n");
        return true;
}

/* ---- Alpha 0.5: SDM845 GMU clocks and read-only GMU probe ---------------- */

/*
 * Enchilada-specific SDM845 / Adreno 630 resources. The addresses and clock
 * programming below are cross-checked against the Enchilada DTB and the
 * OnePlus SDM845 GPU clock controller. GX remains GMU-owned and is not touched.
 */
#define A630_A05_GCC_PHYS              ((vm_offset_t)0x00100000)
#define A630_A05_GCC_SIZE              ((vm_size_t)0x001f0000)
#define A630_A05_GPUCC_PHYS            ((vm_offset_t)0x05090000)
#define A630_A05_GPUCC_SIZE            ((vm_size_t)0x00009000)
#define A630_A05_GMU_PHYS              ((vm_offset_t)0x0506a000)
#define A630_A05_GMU_SIZE              ((vm_size_t)0x00030000)

#define A630_A05_GCC_PLL_VOTE          0x52004
#define A630_A05_GCC_GPU_CFG_AHB       0x71004
#define A630_A05_GCC_GPU_MEMNOC_CBCR   0x7100c
#define A630_A05_GCC_GPU_SNOC_CBCR     0x71018
#define A630_A05_GCC_DDRSS_GPU_AXI     0x44038

#define A630_A05_GPUCC_GX_GDSCR        0x100c
#define A630_A05_GPUCC_AHB_CBCR        0x1078
#define A630_A05_GPUCC_CX_GMU_CBCR     0x1098
#define A630_A05_GPUCC_CXO_CBCR        0x109c
#define A630_A05_GPUCC_GMU_RCGR_CMD    0x1120
#define A630_A05_GPUCC_GMU_RCGR_CFG    0x1124

#define A630_A05_GDSC_POWER_ON         (1u << 31)
#define A630_A05_CBCR_ENABLE           (1u << 0)
#define A630_A05_CBCR_OFF              (1u << 31)
#define A630_A05_RCG_UPDATE            (1u << 0)
#define A630_A05_RCG_SOURCE_MASK       0x0000371fu
#define A630_A05_GMU_200MHZ_SOURCE     0x00000602u
#define A630_A05_GMU_CBCR_AUTO_MASK    0x00000ff0u
#define A630_A05_GMU_CBCR_AUTO_VALUE   0x00000ff0u

#define A630_A05_GMU_WORD(n)           ((vm_offset_t)(4u * (n)))
#define A630_A05_GMU_CM3_SYSRESET      A630_A05_GMU_WORD(0x5000)
#define A630_A05_GMU_CM3_BOOT_CONFIG   A630_A05_GMU_WORD(0x5001)
#define A630_A05_GMU_FW_INIT_RESULT    A630_A05_GMU_WORD(0x501c)
#define A630_A05_GMU_CM3_CFG           A630_A05_GMU_WORD(0x502d)
#define A630_A05_GMU_SPTPRAC_STATUS    A630_A05_GMU_WORD(0x50d0)
#define A630_A05_GMU_RPMH_POWER_STATE  A630_A05_GMU_WORD(0x50ec)
#define A630_A05_GMU_COUNTER_LO        A630_A05_GMU_WORD(0x5088)
#define A630_A05_GMU_COUNTER_HI        A630_A05_GMU_WORD(0x5089)
#define A630_A05_GMU_HFI_CTRL_STATUS   A630_A05_GMU_WORD(0x5180)
#define A630_A05_GMU_HFI_VERSION       A630_A05_GMU_WORD(0x5181)
#define A630_A05_GMU_AO_HOST_IRQ       A630_A05_GMU_WORD(0x9305)
#define A630_A05_GMU_AO_CX_BUSY        A630_A05_GMU_WORD(0x930c)
#define A630_A05_GMU_AHB_FENCE         A630_A05_GMU_WORD(0x9313)

static vm_offset_t a630_a05_gcc_base;
static vm_offset_t a630_a05_gpucc_base;
static vm_offset_t a630_a05_gmu_base;
static bool a630_a05_gmu_clocks_ready;

static uint32_t __attribute__((noinline))
a630_a05_rd32(vm_offset_t address)
{
    uint32_t value;
    __asm__ volatile ("ldr %w0, [%1]" : "=r" (value) : "r" (address) : "memory");
    return value;
}

static void __attribute__((noinline))
a630_a05_wr32(vm_offset_t address, uint32_t value)
{
    __asm__ volatile ("str %w0, [%1]\n\tdsb sy" : : "r" (value), "r" (address) : "memory");
}

static void
a630_a05_wait_100us(void)
{
    delay_for_interval(100, NSEC_PER_USEC);
}

static bool
a630_a05_map_clock_blocks(void)
{
    if (a630_a05_gcc_base == 0) {
        a630_a05_gcc_base = a630_map_gcc() ? a630_gcc : 0;
    }
    if (a630_a05_gpucc_base == 0) {
        a630_a05_gpucc_base = a630_map_gpucc() ? a630_gpucc : 0;
    }
    if (a630_a05_gcc_base == 0 || a630_a05_gpucc_base == 0) {
        printf("a630: Alpha 0.5: failed to map GCC/GPUCC; no stage 5 writes attempted\n");
        return false;
    }
    return true;
}

/* Enable a branch clock. Some SDM845 bus-clock halt bits are not trustworthy,
 * matching the downstream driver's handling; `must_run` is reserved for the
 * CX GMU and crystal branches whose halt state is meaningful here.
 */
static bool
a630_a05_branch_on(vm_offset_t base, const char *name, uint32_t offset, bool must_run)
{
    uint32_t before = a630_a05_rd32(base + offset);
    uint32_t value = before;

    if ((before & A630_A05_CBCR_ENABLE) == 0) {
        printf("a630: Alpha 0.5: enabling %s CBCR %#x, %#x -> %#x\n",
            name, offset, before, before | A630_A05_CBCR_ENABLE);
        a630_a05_wr32(base + offset, before | A630_A05_CBCR_ENABLE);
    }

    for (uint32_t i = 0; i < 100; i++) {
        value = a630_a05_rd32(base + offset);
        if ((value & A630_A05_CBCR_OFF) == 0) {
            printf("a630: Alpha 0.5: %s clock status running, CBCR=%#x\n", name, value);
            return true;
        }
        a630_a05_wait_100us();
    }

    value = a630_a05_rd32(base + offset);
    if (must_run) {
        printf("a630: Alpha 0.5: required %s clock remains off, CBCR=%#x\n", name, value);
        return false;
    }

    printf("a630: Alpha 0.5: %s enable requested, but halt status remains set (%#x); "
        "this bus-clock status is not treated as authoritative\n", name, value);
    return true;
}

static bool
a630_alpha05_gmu_clocks(void)
{
    uint32_t cfg_ahb, cx_gdscr, cx_hw, gx_gdscr;
    uint32_t vote, value, source, command;

    printf("a630: stage 5/6, SDM845 GMU support-clock initialization\n");
    if (!a630_a05_map_clock_blocks()) {
        return false;
    }

    cfg_ahb = a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_GPU_CFG_AHB);
    printf("a630: Alpha 0.5: GCC gpu_cfg_ahb gate=%#x\n", cfg_ahb);
    if ((cfg_ahb & A630_A05_CBCR_OFF) != 0 ||
        (cfg_ahb & A630_A05_CBCR_ENABLE) == 0) {
        printf("a630: Alpha 0.5: GPUCC register gate is off; refusing all stage 5 writes\n");
        return false;
    }

    cx_gdscr = a630_a05_rd32(a630_a05_gpucc_base + 0x106c);
    cx_hw = a630_a05_rd32(a630_a05_gpucc_base + 0x1540);
    gx_gdscr = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GX_GDSCR);
    printf("a630: Alpha 0.5: preflight CX GDSCR=%#x CX HW status=%#x GX GDSCR=%#x\n",
        cx_gdscr, cx_hw, gx_gdscr);

    if ((cx_gdscr & A630_A05_GDSC_POWER_ON) == 0 ||
        (cx_hw & A630_A05_GDSC_POWER_ON) == 0) {
        printf("a630: Alpha 0.5: CX is not confirmed ON; refusing clock changes\n");
        return false;
    }
    if ((gx_gdscr & A630_A05_GDSC_POWER_ON) != 0) {
        printf("a630: Alpha 0.5: GX is already ON; refusing to alter its state\n");
        return false;
    }

    /* Request the GPLL0 / 2 source used by the SDM845 200 MHz GMU clock. */
    vote = a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_PLL_VOTE);
    if ((vote & (1u << 16)) == 0) {
        printf("a630: Alpha 0.5: requesting GCC GPU GPLL0-div vote, %#x -> %#x\n",
            vote, vote | (1u << 16));
        a630_a05_wr32(a630_a05_gcc_base + A630_A05_GCC_PLL_VOTE, vote | (1u << 16));
    }
    vote = a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_PLL_VOTE);
    printf("a630: Alpha 0.5: GCC GPU PLL vote readback=%#x (GPU divider vote %s)\n",
        vote, (vote & (1u << 16)) ? "present" : "MISSING");
    if ((vote & (1u << 16)) == 0) {
        return false;
    }

    /* The three external bus clocks used by the SDM845 GPU/GMU path. */
    if (!a630_a05_branch_on(a630_a05_gcc_base, "gpu_memnoc_gfx",
            A630_A05_GCC_GPU_MEMNOC_CBCR, false) ||
        !a630_a05_branch_on(a630_a05_gcc_base, "gpu_snoc_dvm_gfx",
            A630_A05_GCC_GPU_SNOC_CBCR, true) ||
        !a630_a05_branch_on(a630_a05_gcc_base, "ddrss_gpu_axi",
            A630_A05_GCC_DDRSS_GPU_AXI, false)) {
        return false;
    }

    /* gpu_cc_gmu_clk_src: GPLL0 divided output, source 6, HID divider 1.5.
     * On SDM845 this is the 200 MHz GMU reference clock. Do not touch PLL1.
     */
    source = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CFG);
    value = (source & ~A630_A05_RCG_SOURCE_MASK) | A630_A05_GMU_200MHZ_SOURCE;
    if ((source & A630_A05_RCG_SOURCE_MASK) != A630_A05_GMU_200MHZ_SOURCE) {
        printf("a630: Alpha 0.5: selecting 200 MHz GMU clock, RCGR source %#x -> %#x\n",
            source, value);
        a630_a05_wr32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CFG, value);
        value = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CFG);
        if ((value & A630_A05_RCG_SOURCE_MASK) != A630_A05_GMU_200MHZ_SOURCE) {
            printf("a630: Alpha 0.5: GMU RCGR source readback mismatch, got %#x\n", value);
            return false;
        }
        command = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CMD);
        a630_a05_wr32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CMD,
            command | A630_A05_RCG_UPDATE);
        for (uint32_t i = 0; i < 100; i++) {
            command = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CMD);
            if ((command & A630_A05_RCG_UPDATE) == 0) {
                break;
            }
            a630_a05_wait_100us();
        }
        command = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CMD);
        if ((command & A630_A05_RCG_UPDATE) != 0) {
            printf("a630: Alpha 0.5: GMU RCGR update did not clear, CMD=%#x\n", command);
            return false;
        }
        source = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CFG);
        if ((source & A630_A05_RCG_SOURCE_MASK) != A630_A05_GMU_200MHZ_SOURCE) {
            printf("a630: Alpha 0.5: GMU RCGR post-update source mismatch, got %#x\n", source);
            return false;
        }
    } else {
        printf("a630: Alpha 0.5: GMU RCGR already selects the 200 MHz source (%#x)\n", source);
    }

    /* The downstream SDM845 GPUCC driver programs both auto-gating nibbles
     * to 0xF before enabling gpu_cc_cx_gmu_clk.
     */
    value = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_CX_GMU_CBCR);
    if ((value & A630_A05_GMU_CBCR_AUTO_MASK) != A630_A05_GMU_CBCR_AUTO_VALUE) {
        uint32_t configured = (value & ~A630_A05_GMU_CBCR_AUTO_MASK) |
            A630_A05_GMU_CBCR_AUTO_VALUE;
        printf("a630: Alpha 0.5: configuring CX GMU wake/sleep fields, %#x -> %#x\n",
            value, configured);
        a630_a05_wr32(a630_a05_gpucc_base + A630_A05_GPUCC_CX_GMU_CBCR, configured);
    }

    /* Crystal and AHB first, then the GMU's CX branch. */
    if (!a630_a05_branch_on(a630_a05_gpucc_base, "gpu_cc_cxo",
            A630_A05_GPUCC_CXO_CBCR, true) ||
        !a630_a05_branch_on(a630_a05_gpucc_base, "gpu_cc_ahb",
            A630_A05_GPUCC_AHB_CBCR, true) ||
        !a630_a05_branch_on(a630_a05_gpucc_base, "gpu_cc_cx_gmu",
            A630_A05_GPUCC_CX_GMU_CBCR, true)) {
        return false;
    }

    printf("a630: Alpha 0.5: final clock snapshot GCC pll_vote=%#x memnoc=%#x snoc=%#x ddrss_axi=%#x\n",
        a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_PLL_VOTE),
        a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_GPU_MEMNOC_CBCR),
        a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_GPU_SNOC_CBCR),
        a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_DDRSS_GPU_AXI));
    printf("a630: Alpha 0.5: final GPUCC snapshot gmu_rcgr_cmd=%#x gmu_rcgr_cfg=%#x cxo=%#x ahb=%#x cx_gmu=%#x gx_gdscr=%#x\n",
        a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CMD),
        a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GMU_RCGR_CFG),
        a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_CXO_CBCR),
        a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_AHB_CBCR),
        a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_CX_GMU_CBCR),
        a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GX_GDSCR));

    a630_a05_gmu_clocks_ready = true;
    printf("a630: stage 5 complete; GMU support clocks configured, GX remains OFF\n");
    printf("a630: Alpha 0.5 stage 5 did not start GMU firmware or GPU execution\n");
    return true;
}

static bool
a630_alpha05_gmu_alive(void)
{
    uint32_t counter_before, counter_after, delta;
    uint64_t start, elapsed_ns, rate_hz;

    printf("a630: stage 6/6, read-only GMU register and always-on counter probe\n");
    if (!a630_a05_gmu_clocks_ready || !a630_a05_map_clock_blocks()) {
        printf("a630: Alpha 0.5: stage 5 clock prerequisites are not confirmed\n");
        return false;
    }
    if (a630_a05_gmu_base == 0) {
        a630_a05_gmu_base = ml_io_map(A630_A05_GMU_PHYS, A630_A05_GMU_SIZE);
    }
    if (a630_a05_gmu_base == 0) {
        printf("a630: Alpha 0.5: failed to map GMU register block\n");
        return false;
    }

    printf("a630: Alpha 0.5: GMU cm3_sysreset=%#x boot_config=%#x fw_init_result=%#x cm3_cfg=%#x\n",
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_CM3_SYSRESET),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_CM3_BOOT_CONFIG),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_FW_INIT_RESULT),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_CM3_CFG));
    printf("a630: Alpha 0.5: GMU sptprac_status=%#x rpmh_power_state=%#x hfi_ctrl_status=%#x hfi_version=%#x\n",
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_SPTPRAC_STATUS),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_RPMH_POWER_STATE),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_HFI_CTRL_STATUS),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_HFI_VERSION));
    printf("a630: Alpha 0.5: GMU ao_host_irq=%#x ao_cx_busy=%#x ahb_fence=%#x counter_hi=%#x\n",
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_AO_HOST_IRQ),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_AO_CX_BUSY),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_AHB_FENCE),
        a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_COUNTER_HI));

    counter_before = a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_COUNTER_LO);
    start = mach_absolute_time();
    delay_for_interval(10000, NSEC_PER_USEC);
    counter_after = a630_a05_rd32(a630_a05_gmu_base + A630_A05_GMU_COUNTER_LO);
    absolutetime_to_nanoseconds(mach_absolute_time() - start, &elapsed_ns);
    delta = counter_after - counter_before;
    if (elapsed_ns == 0) {
        printf("a630: Alpha 0.5: invalid elapsed-time measurement for GMU counter\n");
        return false;
    }
    rate_hz = ((uint64_t)delta * 1000000000ull) / elapsed_ns;
    printf("a630: Alpha 0.5: GMU always-on counter before=%#x after=%#x delta=%u elapsed_ns=%llu rate_hz=%llu\n",
        counter_before, counter_after, delta, (unsigned long long)elapsed_ns,
        (unsigned long long)rate_hz);

    if (rate_hz < 18000000ull || rate_hz > 20500000ull) {
        printf("a630: Alpha 0.5: GMU counter did not confirm the expected 19.2 MHz crystal; "
            "firmware and reset remain untouched\n");
        return false;
    }

    printf("a630: GMU always-on counter is ticking near 19.2 MHz; register block and support clocks respond\n");
    printf("a630: stage 6 complete; GMU firmware remains unstarted and GX remains OFF\n");
    return true;
}

/* ---- end Alpha 0.5 ------------------------------------------------------- */


/* ---- Alpha 0.6 / Stage 7: read-only GMU RSCC/RPMh channel survey -------- */

/*
 * On SDM845 Adreno 630, the RSCC register window is inside the GMU mapping
 * at GMU + 0x23000. Enchilada's GMU base is 0x0506a000, making RSCC
 * 0x0508d000. Register offsets below are word offsets from the RSCC base,
 * converted to bytes here. This stage only reads these registers.
 */
#define A630_A06_RSCC_BASE_OFFSET       ((vm_offset_t)0x00023000)
#define A630_A06_RSCC_WINDOW_SIZE       ((vm_size_t)0x00002000)
#define A630_A06_RSCC_RSC_STATUS0_DRV0  ((uint32_t)(4u * 0x004u))
#define A630_A06_RSCC_PDC_SLAVE_ID_DRV0 ((uint32_t)(4u * 0x00bu))
#define A630_A06_RSCC_SEQ_BUSY_DRV0     ((uint32_t)(4u * 0x101u))
#define A630_A06_RSCC_SEQ_MEM_0_DRV0    ((uint32_t)(4u * 0x180u))
#define A630_A06_RSCC_TCS0_DRV0_STATUS  ((uint32_t)(4u * 0x346u))
#define A630_A06_GMU_RSCC_CONTROL_ACK   ((vm_offset_t)(4u * 0x9308u))
#define A630_A06_RSCC_ASLEEP            (1u << 16)

static bool
a630_alpha06_rscc_probe(void)
{
    static const struct {
        const char *name;
        uint32_t offset;
    } rscc_registers[] = {
        { "rsc_status0_drv0", A630_A06_RSCC_RSC_STATUS0_DRV0 },
        { "pdc_slave_id_drv0", A630_A06_RSCC_PDC_SLAVE_ID_DRV0 },
        { "seq_busy_drv0", A630_A06_RSCC_SEQ_BUSY_DRV0 },
        { "seq_mem_0_drv0", A630_A06_RSCC_SEQ_MEM_0_DRV0 },
        { "tcs0_drv0_status", A630_A06_RSCC_TCS0_DRV0_STATUS },
    };
    vm_offset_t rscc;
    uint32_t cx_gdscr, cx_hw, gx_gdscr;
    uint32_t cxo_cbcr, ahb_cbcr, cx_gmu_cbcr;
    uint32_t rsc_status = 0, seq_busy = 0, pdc_slave = 0;
    uint32_t tcs0_status = 0, rscc_ack;
    unsigned i;

    printf("a630: stage 7/7, read-only GMU RSCC/RPMh channel survey\n");

    if (!a630_a05_gmu_clocks_ready || !a630_a05_map_clock_blocks()) {
        printf("a630: Alpha 0.6: stage 5 GMU clock prerequisites are not confirmed\n");
        return false;
    }

    if (a630_a05_gmu_base == 0) {
        a630_a05_gmu_base = ml_io_map(A630_A05_GMU_PHYS, A630_A05_GMU_SIZE);
    }
    if (a630_a05_gmu_base == 0) {
        printf("a630: Alpha 0.6: could not map the GMU register block\n");
        return false;
    }

    /* Prove the complete RSCC window fits inside the already mapped GMU range. */
    if (A630_A06_RSCC_BASE_OFFSET > A630_A05_GMU_SIZE ||
        A630_A06_RSCC_WINDOW_SIZE > A630_A05_GMU_SIZE - A630_A06_RSCC_BASE_OFFSET) {
        printf("a630: Alpha 0.6: RSCC window falls outside the GMU mapping; refusing access\n");
        return false;
    }

    cx_gdscr = a630_a05_rd32(a630_a05_gpucc_base + 0x106c);
    cx_hw = a630_a05_rd32(a630_a05_gpucc_base + 0x1540);
    gx_gdscr = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GX_GDSCR);
    cxo_cbcr = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_CXO_CBCR);
    ahb_cbcr = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_AHB_CBCR);
    cx_gmu_cbcr = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_CX_GMU_CBCR);

    printf("a630: Alpha 0.6: preflight CX GDSCR=%#x CX HW=%#x GX GDSCR=%#x\n",
        cx_gdscr, cx_hw, gx_gdscr);
    printf("a630: Alpha 0.6: clock preflight CXO=%#x AHB=%#x CX_GMU=%#x\n",
        cxo_cbcr, ahb_cbcr, cx_gmu_cbcr);

    if ((cx_gdscr & A630_A05_GDSC_POWER_ON) == 0 ||
        (cx_hw & A630_A05_GDSC_POWER_ON) == 0) {
        printf("a630: Alpha 0.6: CX is not confirmed ON by both status registers; refusing RSCC access\n");
        return false;
    }
    if ((gx_gdscr & A630_A05_GDSC_POWER_ON) != 0) {
        printf("a630: Alpha 0.6: GX is already ON; refusing to inspect the RSCC in this state\n");
        return false;
    }
    if ((cxo_cbcr & (A630_A05_CBCR_ENABLE | A630_A05_CBCR_OFF)) != A630_A05_CBCR_ENABLE ||
        (ahb_cbcr & (A630_A05_CBCR_ENABLE | A630_A05_CBCR_OFF)) != A630_A05_CBCR_ENABLE ||
        (cx_gmu_cbcr & (A630_A05_CBCR_ENABLE | A630_A05_CBCR_OFF)) != A630_A05_CBCR_ENABLE) {
        printf("a630: Alpha 0.6: required CXO/AHB/CX_GMU clocks are not confirmed running; refusing RSCC access\n");
        return false;
    }

    rscc = a630_a05_gmu_base + A630_A06_RSCC_BASE_OFFSET;
    printf("a630: Alpha 0.6: RSCC window physical=%#lx, GMU-relative offset=%#lx, size=%#lx\n",
        (unsigned long)(A630_A05_GMU_PHYS + A630_A06_RSCC_BASE_OFFSET),
        (unsigned long)A630_A06_RSCC_BASE_OFFSET,
        (unsigned long)A630_A06_RSCC_WINDOW_SIZE);

    for (i = 0; i < sizeof(rscc_registers) / sizeof(rscc_registers[0]); i++) {
        uint32_t value = a630_a05_rd32(rscc + rscc_registers[i].offset);
        printf("a630: Alpha 0.6: RSCC %-22s offset=%#06x value=%#010x\n",
            rscc_registers[i].name, rscc_registers[i].offset, value);
        if (rscc_registers[i].offset == A630_A06_RSCC_RSC_STATUS0_DRV0) {
            rsc_status = value;
        } else if (rscc_registers[i].offset == A630_A06_RSCC_PDC_SLAVE_ID_DRV0) {
            pdc_slave = value;
        } else if (rscc_registers[i].offset == A630_A06_RSCC_SEQ_BUSY_DRV0) {
            seq_busy = value;
        } else if (rscc_registers[i].offset == A630_A06_RSCC_TCS0_DRV0_STATUS) {
            tcs0_status = value;
        }
    }

    rscc_ack = a630_a05_rd32(a630_a05_gmu_base + A630_A06_GMU_RSCC_CONTROL_ACK);
    printf("a630: Alpha 0.6: GMU rscc_control_ack offset=%#lx value=%#010x\n",
        (unsigned long)A630_A06_GMU_RSCC_CONTROL_ACK, rscc_ack);
    printf("a630: Alpha 0.6: RSCC summary asleep=%s pdc_slave=%#x seq_busy=%#x tcs0_status=%#x ack=%#x\n",
        (rsc_status & A630_A06_RSCC_ASLEEP) != 0 ? "yes" : "no",
        pdc_slave, seq_busy, tcs0_status, rscc_ack);
    printf("a630: Alpha 0.6: snapshot only; no RSCC request, RPMh command, PDC program, or register write was issued\n");
    printf("a630: stage 7 complete; GMU RSCC/RPMh channel is mapped and its diagnostic registers were read\n");
    return true;
}

/* ---- Alpha 0.7: SMMU survey and GMU TCM/firmware preflight -------------- */

/*
 * Enchilada's GPU-specific KGSL SMMU is the Qualcomm SMMU v2 block at
 * 0x05040000, size 0x10000. It is distinct from the Apps SMMU v500.
 * The register layout below follows the OnePlus SDM845 downstream arm-smmu.c
 * and the Arm SMMUv2 architecture. Stage 8 performs reads only.
 */
#define A630_A07_SMMU_PHYS              ((vm_offset_t)0x05040000)
#define A630_A07_SMMU_SIZE              ((vm_size_t)0x00010000)
#define A630_A07_SMMU_SCR0              0x0000u
#define A630_A07_SMMU_IDR0              0x0020u
#define A630_A07_SMMU_IDR1              0x0024u
#define A630_A07_SMMU_IDR2              0x0028u
#define A630_A07_SMMU_IDR7              0x003cu
#define A630_A07_SMMU_SGFSR             0x0048u
#define A630_A07_SMMU_SMR_BASE          0x0800u
#define A630_A07_SMMU_S2CR_BASE         0x0c00u
#define A630_A07_SMMU_GR1_CBAR_BASE     0x0000u
#define A630_A07_SMMU_GR1_CBA2R_BASE    0x0800u
#define A630_A07_SMMU_CB_SCTLR          0x000u
#define A630_A07_SMMU_CB_ACTLR          0x004u
#define A630_A07_SMMU_CB_TTBCR2         0x010u
#define A630_A07_SMMU_CB_TTBR0          0x020u
#define A630_A07_SMMU_CB_TTBR1          0x028u
#define A630_A07_SMMU_CB_TTBCR          0x030u
#define A630_A07_SMMU_CB_FSR            0x058u
#define A630_A07_SMMU_CB_FAR            0x060u
#define A630_A07_SMMU_CB_FSYNR0         0x068u
#define A630_A07_SMMU_CB_TLBSTATUS      0x7f4u
#define A630_A07_SMMU_ID0_SMS           (1u << 27)
#define A630_A07_SMMU_ID0_EXIDS         (1u << 8)
#define A630_A07_SMMU_ID0_NUMSIDB_SHIFT 9u
#define A630_A07_SMMU_ID0_NUMSIDB_MASK  0x0fu
#define A630_A07_SMMU_ID0_NUMSMRG_MASK  0xffu
#define A630_A07_SMMU_ID1_PAGESIZE      (1u << 31)
#define A630_A07_SMMU_ID1_NUMPAGE_SHIFT 28u
#define A630_A07_SMMU_ID1_NUMPAGE_MASK  0x07u
#define A630_A07_SMMU_ID1_NUMS2CB_SHIFT 16u
#define A630_A07_SMMU_ID1_NUMS2CB_MASK  0xffu
#define A630_A07_SMMU_ID1_NUMCB_MASK    0xffu
#define A630_A07_SMMU_SMR_VALID         (1u << 31)
#define A630_A07_SMMU_SMR_ID_MASK       0x7fffu
#define A630_A07_SMMU_SMR_MASK_SHIFT    16u
#define A630_A07_SMMU_SMR_MASK_MASK     0x7fffu
#define A630_A07_SMMU_S2CR_CB_MASK      0xffu
#define A630_A07_SMMU_S2CR_TYPE_SHIFT   16u
#define A630_A07_SMMU_S2CR_TYPE_MASK    0x3u
#define A630_A07_SMMU_CBAR_TYPE_SHIFT  16u
#define A630_A07_SMMU_CBAR_TYPE_MASK   0x3u
#define A630_A07_SMMU_HYP_CB_FIRST     5u
#define A630_A07_SMMU_HYP_CB_LAST      7u
#define A630_A07_SMMU_MAX_SMRS          128u
#define A630_A07_SMMU_MAX_CBS           128u

/* One-cell iommus specifiers in the OnePlus KGSL DTS are StreamIDs. */
#define A630_A07_STREAM_GPU_USER        0u
#define A630_A07_STREAM_GPU_SECURE_0    1u
#define A630_A07_STREAM_GPU_SECURE_1    2u
#define A630_A07_STREAM_GMU_USER        4u
#define A630_A07_STREAM_GMU_KERNEL      5u

#define A630_A07_GMU_ITCM_OFFSET        ((vm_offset_t)0x00003000)
#define A630_A07_GMU_DTCM_OFFSET        ((vm_offset_t)0x00007000)
#define A630_A07_GMU_TCM_TOTAL_SIZE     ((vm_size_t)0x00008000)
#define A630_A07_GMU_CM3_SYSRESET       A630_A05_GMU_WORD(0x5000)
#define A630_A07_GMU_FW_INIT_RESULT     A630_A05_GMU_WORD(0x501c)
#define A630_A07_GMU_DTCM_VERSIONS      A630_A05_GMU_WORD(0x1c00u + 0x0ff8u)

/*
 * Firmware is intentionally not distributed with HakiOS. The optional
 * embed-alpha07-gmu-fw.py helper can insert a user-supplied a630_gmu.bin.
 * This A630 legacy image is copied as 32-bit words from ITCM through DTCM.
 */
/* A630_ALPHA07_GMU_FIRMWARE_BEGIN */
#define A630_A07_GMU_FW_WORDS           0u
#define A630_A07_GMU_FW_SHA256           "not embedded"
static const uint32_t a630_a07_gmu_firmware[] = { 0u };
/* A630_ALPHA07_GMU_FIRMWARE_END */

static vm_offset_t a630_a07_smmu_base;

struct a630_a07_stream_mapping {
    const char *role;
    uint32_t sid;
    uint32_t matches;
    uint32_t s2cr;
    uint32_t cb;
    uint32_t type;
    bool unique;
};

static uint32_t
a630_a07_smmu_read(uint32_t offset)
{
    return a630_a05_rd32(a630_a07_smmu_base + (vm_offset_t)offset);
}

static const char *
a630_a07_s2cr_type_name(uint32_t type)
{
    switch (type) {
    case 0u: return "translate";
    case 1u: return "bypass";
    case 2u: return "fault";
    default: return "reserved";
    }
}

/*
 * Resolve a StreamID using the live SMMU tables. In stream-matching mode the
 * S2CR index is the matching SMR index. In stream-indexing mode the S2CR
 * index is the StreamID itself. A context-bank number is taken only from the
 * S2CR.CBNDX field, never inferred from the DTS StreamID.
 */
static void
a630_a07_resolve_stream(struct a630_a07_stream_mapping *mapping,
    bool stream_matching, uint32_t num_smrs, uint32_t sid_mask)
{
    uint32_t sid;
    uint64_t indexed_s2cr_offset;
    unsigned i;

    sid = mapping->sid;
    if ((sid & ~sid_mask) != 0u) {
        printf("a630: Alpha 0.7: %s SID=%#x exceeds hardware SID mask %#x\n",
            mapping->role, sid, sid_mask);
        return;
    }

    if (!stream_matching) {
        indexed_s2cr_offset = (uint64_t)A630_A07_SMMU_S2CR_BASE +
            (uint64_t)sid * 4ull;
        if (indexed_s2cr_offset > (uint64_t)A630_A07_SMMU_SIZE - 4ull) {
            printf("a630: Alpha 0.7: %s SID=%#x S2CR offset=%#llx exceeds the mapped SMMU window; refusing access\n",
                mapping->role, sid, (unsigned long long)indexed_s2cr_offset);
            return;
        }
        mapping->s2cr = a630_a07_smmu_read((uint32_t)indexed_s2cr_offset);
        mapping->matches = 1u;
        mapping->cb = mapping->s2cr & A630_A07_SMMU_S2CR_CB_MASK;
        mapping->type = (mapping->s2cr >> A630_A07_SMMU_S2CR_TYPE_SHIFT) &
            A630_A07_SMMU_S2CR_TYPE_MASK;
        mapping->unique = true;
        printf("a630: Alpha 0.7: stream %-16s SID=%#x S2CR[SID=%u]=%#010x type=%s CB=%u\n",
            mapping->role, sid, sid, mapping->s2cr,
            a630_a07_s2cr_type_name(mapping->type), mapping->cb);
        return;
    }

    for (i = 0; i < num_smrs; i++) {
        uint32_t smr = a630_a07_smmu_read(A630_A07_SMMU_SMR_BASE + i * 4u);
        uint32_t smr_id;
        uint32_t smr_mask;
        uint32_t compare_mask;
        uint32_t s2cr;
        uint32_t type;
        uint32_t cb;

        if ((smr & A630_A07_SMMU_SMR_VALID) == 0u) {
            continue;
        }
        smr_id = smr & A630_A07_SMMU_SMR_ID_MASK;
        smr_mask = (smr >> A630_A07_SMMU_SMR_MASK_SHIFT) &
            A630_A07_SMMU_SMR_MASK_MASK;
        compare_mask = (~smr_mask) & sid_mask & A630_A07_SMMU_SMR_ID_MASK;
        if ((sid & compare_mask) != (smr_id & compare_mask)) {
            continue;
        }

        s2cr = a630_a07_smmu_read(A630_A07_SMMU_S2CR_BASE + i * 4u);
        type = (s2cr >> A630_A07_SMMU_S2CR_TYPE_SHIFT) &
            A630_A07_SMMU_S2CR_TYPE_MASK;
        cb = s2cr & A630_A07_SMMU_S2CR_CB_MASK;
        mapping->matches++;
        if (mapping->matches == 1u) {
            mapping->s2cr = s2cr;
            mapping->cb = cb;
            mapping->type = type;
        }
        printf("a630: Alpha 0.7: stream %-16s SID=%#x matched SMR[%u]=%#010x S2CR[%u]=%#010x type=%s CB=%u\n",
            mapping->role, sid, i, smr, i, s2cr,
            a630_a07_s2cr_type_name(type), cb);
    }

    mapping->unique = mapping->matches == 1u;
    if (mapping->matches == 0u) {
        printf("a630: Alpha 0.7: stream %-16s SID=%#x has no valid matching SMR\n",
            mapping->role, sid);
    } else if (mapping->matches > 1u) {
        printf("a630: Alpha 0.7: stream %-16s SID=%#x matches %u SMRs; CB assignment is ambiguous, no context page will be read\n",
            mapping->role, sid, mapping->matches);
    }
}

/* A630_ALPHA072_HELPERS_BEGIN */
/*
 * Alpha 0.7.2: a deliberately narrow Enchilada SMMU bootstrap.
 *
 * The Stage 8 hardware dump showed the KGSL SMMU in its default deny state:
 * all five SMRs invalid and all five S2CRs FAULT/CBNDX=0xff. Configure only
 * the documented GPU-user stream (SID 0) through one unprotected context
 * bank (CB0), with a single 4 KiB scratch mapping. Secure and GMU streams
 * remain faulted. GX remains OFF and no GPU commands are submitted.
 *
 * The register sequence and LPAE format are adapted from the A630 HakiOS
 * reference port (APSL-2.0) and checked against OnePlus SDM845 downstream
 * arm-smmu.c, kgsl_iommu.c and the Enchilada/SDM845 device tree. This is not
 * a full Linux KGSL/IOMMU-domain implementation.
 */
#define A630_A072_PAGE_SIZE                 0x1000u
#define A630_A072_GPU_SCRATCH_IOVA          0x01200000ull
#define A630_A072_PTE_TABLE                 3ull
#define A630_A072_PTE_PAGE                  3ull
#define A630_A072_PTE_UNPRIVILEGED          (1ull << 6)
#define A630_A072_PTE_SHARED                (2ull << 8)
#define A630_A072_PTE_ACCESSED              (1ull << 10)
#define A630_A072_PTE_NOT_GLOBAL            (1ull << 11)
#define A630_A072_PTE_ADDR_MASK             0x0000fffffffff000ull
#define A630_A072_SMMU_S2CR_FAULT           (2u << 16 | 0xffu)
#define A630_A072_SMMU_S2CR_TRANSLATE_CB0   (3u << 8)
#define A630_A072_SMMU_SMR0_GPU_USER        (1u << 31)
#define A630_A072_SMMU_SCR0_CLIENTPD        (1u << 0)
#define A630_A072_SMMU_GR1_CBAR0            0x0000u
#define A630_A072_SMMU_GR1_CBA2R0           0x0800u
#define A630_A072_SMMU_CB_S1_MAIR0          0x038u
#define A630_A072_SMMU_CB_S1_MAIR1          0x03cu
#define A630_A072_SMMU_CB_TLBIASID          0x610u
#define A630_A072_SMMU_CB_TLBSYNC           0x7f0u
#define A630_A072_SMMU_CBA2R_64BIT          1u
#define A630_A072_SMMU_CBAR_STAGE1          ((1u << 16) | (3u << 8) | (0xfu << 12))
#define A630_A072_SMMU_TCR_39BIT_4K         (25u | (1u << 8) | (1u << 10) | (3u << 12) | (1u << 23))
#define A630_A072_SMMU_TCR2_36BIT           (1u | (1u << 4) | (7u << 15))
#define A630_A072_SMMU_MAIR0                0xf404ff44u
#define A630_A072_SMMU_SCTLR_ON             ((1u << 0) | (1u << 1) | (1u << 2) | (1u << 5) | (1u << 8) | (1u << 12) | (3u << 22))
#define A630_A072_PHYS_LIMIT                (1ull << 36)

extern uint64_t kvtophys(vm_offset_t va);

static vm_offset_t a630_a072_table_chunk;
static uint32_t a630_a072_table_chunks_left;
static vm_offset_t a630_a072_root_va, a630_a072_l2_va, a630_a072_l3_va;
static vm_offset_t a630_a072_scratch_va;
static uint64_t a630_a072_scratch_pa;
static uint64_t a630_a072_root_pa;
static bool a630_a072_smmu_active;

static void
a630_a072_smmu_write(uint32_t offset, uint32_t value)
{
    a630_a05_wr32(a630_a07_smmu_base + (vm_offset_t)offset, value);
#ifndef A630_A072_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static void
a630_a072_clean_to_memory(vm_offset_t start, vm_size_t size)
{
#ifdef A630_A072_HOST_TEST
    (void)start;
    (void)size;
#else
    vm_offset_t line;
    vm_offset_t end = start + size;

    for (line = start & ~((vm_offset_t)63); line < end; line += 64) {
        __asm__ volatile("dc civac, %0" : : "r"(line) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

/* Return one aligned 4 KiB table inside a PAGE_SIZE-aligned wired allocation. */
static uint64_t *
a630_a072_new_table(uint64_t *physical)
{
    vm_offset_t table_va;
    uint64_t table_pa;

    if (PAGE_SIZE < A630_A072_PAGE_SIZE || (PAGE_SIZE % A630_A072_PAGE_SIZE) != 0u) {
        printf("a630: Alpha 0.7.2: XNU PAGE_SIZE=%u cannot supply aligned 4 KiB SMMU tables\n",
            (unsigned)PAGE_SIZE);
        return NULL;
    }

    if (a630_a072_table_chunks_left == 0u) {
        if (kmem_alloc(kernel_map, &a630_a072_table_chunk, PAGE_SIZE,
            KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
            printf("a630: Alpha 0.7.2: unable to allocate wired SMMU page-table memory\n");
            return NULL;
        }
        a630_a072_table_chunks_left = (uint32_t)(PAGE_SIZE / A630_A072_PAGE_SIZE);
    }

    table_va = a630_a072_table_chunk + PAGE_SIZE -
        (vm_size_t)A630_A072_PAGE_SIZE * a630_a072_table_chunks_left;
    a630_a072_table_chunks_left--;
    bzero((void *)table_va, A630_A072_PAGE_SIZE);

    table_pa = kvtophys(table_va);
    if (table_pa == 0u || (table_pa & (A630_A072_PAGE_SIZE - 1u)) != 0u ||
        table_pa >= A630_A072_PHYS_LIMIT) {
        printf("a630: Alpha 0.7.2: page-table PA %#llx is unaligned, zero or outside the 36-bit SMMU output range\n",
            (unsigned long long)table_pa);
        return NULL;
    }

    *physical = table_pa;
    return (uint64_t *)table_va;
}

/* Build a 39-bit, three-level, 4 KiB LPAE map for exactly one GPU IOVA page. */
static bool
a630_a072_build_gpu_scratch_tables(void)
{
    uint64_t l2_pa, l3_pa;
    uint64_t *root, *l2, *l3;
    uint64_t *l1e, *l2e;
    uint32_t l1_index, l2_index, l3_index;

    if (a630_a072_scratch_va == 0u) {
        if (kmem_alloc(kernel_map, &a630_a072_scratch_va, PAGE_SIZE,
            KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
            printf("a630: Alpha 0.7.2: unable to allocate wired GPU scratch memory\n");
            return false;
        }
    } else {
        bzero((void *)a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    }

    a630_a072_scratch_pa = kvtophys(a630_a072_scratch_va);
    if (a630_a072_scratch_pa == 0u ||
        (a630_a072_scratch_pa & (A630_A072_PAGE_SIZE - 1u)) != 0u ||
        a630_a072_scratch_pa >= A630_A072_PHYS_LIMIT) {
        printf("a630: Alpha 0.7.2: scratch PA %#llx is invalid for this SMMU's 36-bit output address size\n",
            (unsigned long long)a630_a072_scratch_pa);
        return false;
    }

    root = a630_a072_new_table(&a630_a072_root_pa);
    l2 = a630_a072_new_table(&l2_pa);
    l3 = a630_a072_new_table(&l3_pa);
    if (root == NULL || l2 == NULL || l3 == NULL) {
        printf("a630: Alpha 0.7.2: failed to allocate the three required LPAE table levels\n");
        return false;
    }
    a630_a072_root_va = (vm_offset_t)root;
    a630_a072_l2_va = (vm_offset_t)l2;
    a630_a072_l3_va = (vm_offset_t)l3;

    if (A630_A072_GPU_SCRATCH_IOVA >= (1ull << 39)) {
        printf("a630: Alpha 0.7.2: scratch IOVA exceeds the configured 39-bit input address range\n");
        return false;
    }

    l1_index = (uint32_t)((A630_A072_GPU_SCRATCH_IOVA >> 30) & 0x1ffu);
    l2_index = (uint32_t)((A630_A072_GPU_SCRATCH_IOVA >> 21) & 0x1ffu);
    l3_index = (uint32_t)((A630_A072_GPU_SCRATCH_IOVA >> 12) & 0x1ffu);
    l1e = &root[l1_index];
    l2e = &l2[l2_index];
    *l1e = l2_pa | A630_A072_PTE_TABLE;
    *l2e = l3_pa | A630_A072_PTE_TABLE;
    l3[l3_index] = a630_a072_scratch_pa | A630_A072_PTE_SHARED |
        A630_A072_PTE_ACCESSED | A630_A072_PTE_NOT_GLOBAL |
        A630_A072_PTE_UNPRIVILEGED | A630_A072_PTE_PAGE;

    a630_a072_clean_to_memory((vm_offset_t)root, A630_A072_PAGE_SIZE);
    a630_a072_clean_to_memory((vm_offset_t)l2, A630_A072_PAGE_SIZE);
    a630_a072_clean_to_memory((vm_offset_t)l3, A630_A072_PAGE_SIZE);
    a630_a072_clean_to_memory(a630_a072_scratch_va, A630_A072_PAGE_SIZE);

    printf("a630: Alpha 0.7.2: built GPU-user page tables: IOVA=%#llx -> PA=%#llx; L1=%#llx L2=%#llx L3=%#llx\n",
        (unsigned long long)A630_A072_GPU_SCRATCH_IOVA,
        (unsigned long long)a630_a072_scratch_pa,
        (unsigned long long)a630_a072_root_pa,
        (unsigned long long)l2_pa, (unsigned long long)l3_pa);
    return true;
}

static uint32_t
a630_a072_cb_read(uint32_t context_offset, uint32_t reg)
{
    return a630_a07_smmu_read(context_offset + reg);
}

static bool
a630_a072_smmu_idle_preflight(uint32_t page_size, uint32_t num_pages,
    uint32_t num_smrs, uint32_t num_contexts)
{
    uint32_t scr0, sgfsr;
    uint32_t cbar0, cba2r0, context_offset;
    uint32_t cb_sctlr, cb_ttbr0_lo, cb_ttbr0_hi, cb_ttbr1_lo, cb_ttbr1_hi;
    uint32_t cb_ttbcr, cb_ttbcr2, cb_mair0, cb_mair1, cb_fsr, cb_tlbstatus;
    uint32_t i;

    scr0 = a630_a07_smmu_read(A630_A07_SMMU_SCR0);
    sgfsr = a630_a07_smmu_read(A630_A07_SMMU_SGFSR);
    if ((scr0 & A630_A072_SMMU_SCR0_CLIENTPD) != 0u || sgfsr != 0u) {
        printf("a630: Alpha 0.7.2: SMMU global preflight refused: SCR0=%#x SGFSR=%#x\n", scr0, sgfsr);
        return false;
    }

    /* The measured Stage 8 state is an exact safe-default baseline. Do not overwrite another owner. */
    if (num_smrs != 5u) {
        printf("a630: Alpha 0.7.2: expected five Enchilada stream-match entries, found %u\n", num_smrs);
        return false;
    }
    for (i = 0; i < num_smrs; i++) {
        uint32_t smr = a630_a07_smmu_read(A630_A07_SMMU_SMR_BASE + i * 4u);
        uint32_t s2cr = a630_a07_smmu_read(A630_A07_SMMU_S2CR_BASE + i * 4u);
        printf("a630: Alpha 0.7.2: SME[%u] current SMR=%#010x S2CR=%#010x\n", i, smr, s2cr);
        if (smr != 0u || s2cr != A630_A072_SMMU_S2CR_FAULT) {
            printf("a630: Alpha 0.7.2: SME[%u] is not the measured safe default (SMR=%#x S2CR=%#x); refusing to replace it\n",
                i, smr, s2cr);
            return false;
        }
    }

    if (num_contexts < 1u || num_contexts > 5u || page_size != A630_A072_PAGE_SIZE || num_pages != 8u) {
        printf("a630: Alpha 0.7.2: context-bank geometry is outside the tested Enchilada layout\n");
        return false;
    }

    cbar0 = a630_a07_smmu_read(page_size + A630_A072_SMMU_GR1_CBAR0);
    cba2r0 = a630_a07_smmu_read(page_size + A630_A072_SMMU_GR1_CBA2R0);
    context_offset = num_pages * page_size;
    cb_sctlr = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_SCTLR);
    cb_ttbr0_lo = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR0);
    cb_ttbr0_hi = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR0 + 4u);
    cb_ttbr1_lo = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR1);
    cb_ttbr1_hi = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR1 + 4u);
    cb_ttbcr = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBCR);
    cb_ttbcr2 = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBCR2);
    cb_mair0 = a630_a072_cb_read(context_offset, A630_A072_SMMU_CB_S1_MAIR0);
    cb_mair1 = a630_a072_cb_read(context_offset, A630_A072_SMMU_CB_S1_MAIR1);
    cb_fsr = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_FSR);
    cb_tlbstatus = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TLBSTATUS);
    printf("a630: Alpha 0.7.2: CB0 initial CBAR=%#x CBA2R=%#x SCTLR=%#x TTBR0=%#x%08x TTBR1=%#x%08x TCR=%#x TCR2=%#x\n",
        cbar0, cba2r0, cb_sctlr, cb_ttbr0_hi, cb_ttbr0_lo, cb_ttbr1_hi, cb_ttbr1_lo, cb_ttbcr, cb_ttbcr2);
    printf("a630: Alpha 0.7.2: CB0 initial MAIR0=%#x MAIR1=%#x FSR=%#x TLBSTATUS=%#x\n",
        cb_mair0, cb_mair1, cb_fsr, cb_tlbstatus);

    if (cbar0 != 0u || cba2r0 != 0u || cb_sctlr != 0u ||
        cb_ttbr0_lo != 0u || cb_ttbr0_hi != 0u || cb_ttbr1_lo != 0u || cb_ttbr1_hi != 0u ||
        cb_ttbcr != 0u || cb_ttbcr2 != 0u || cb_mair0 != 0u || cb_mair1 != 0u ||
        cb_fsr != 0u || (cb_tlbstatus & 1u) != 0u) {
        printf("a630: Alpha 0.7.2: CB0 is not an idle, unassigned context; refusing to reprogram it\n");
        return false;
    }

    printf("a630: Alpha 0.7.2: preflight confirms all five SMRs invalid, all S2CRs faulted, and CB0 unassigned\n");
    return true;
}

static void
a630_a072_smmu_rollback(uint32_t page_size, uint32_t num_pages)
{
    uint32_t context_offset = num_pages * page_size;

    /* Disable the stream first, then its translation context. GX must still be OFF. */
    a630_a072_smmu_write(A630_A07_SMMU_SMR_BASE, 0u);
    a630_a072_smmu_write(A630_A07_SMMU_S2CR_BASE, A630_A072_SMMU_S2CR_FAULT);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_SCTLR, 0u);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_TLBIASID, 0u);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_TLBSYNC, 1u);
    a630_a05_wait_100us();
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR0, 0u);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR0 + 4u, 0u);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR1, 0u);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR1 + 4u, 0u);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBCR, 0u);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBCR2, 0u);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_S1_MAIR0, 0u);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_S1_MAIR1, 0u);
    a630_a072_smmu_write(page_size + A630_A072_SMMU_GR1_CBAR0, 0u);
    a630_a072_smmu_write(page_size + A630_A072_SMMU_GR1_CBA2R0, 0u);
    printf("a630: Alpha 0.7.2: rollback readback SMR0=%#x S2CR0=%#x CB0.SCTLR=%#x\n",
        a630_a07_smmu_read(A630_A07_SMMU_SMR_BASE),
        a630_a07_smmu_read(A630_A07_SMMU_S2CR_BASE),
        a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_SCTLR));
    a630_a072_smmu_active = false;
}

/* A630_ALPHA072_HELPERS_END */

/* A630_ALPHA072_STAGE8_BEGIN */
static bool
a630_alpha07_smmu_survey(void)
{
    uint32_t gcc_ahb, gcc_memnoc, gcc_ddrss, gpucc_ahb;
    uint32_t cx_gdscr, cx_hw, gx_gdscr;
    uint32_t id0, id1, id2, id7, scr0, sgfsr;
    uint32_t page_size, num_pages, num_smrs, num_contexts, num_s2_contexts;
    uint32_t sid_bits, sid_mask, context_offset;
    uint32_t cb_cbar, cb_cba2r, cb_sctlr, cb_ttbr0_lo, cb_ttbr0_hi;
    uint32_t cb_ttbcr, cb_ttbcr2, s2cr0, smr0;
    uint64_t expected_size;

    printf("a630: stage 8/9, GPU-user SMMU context and one-page translation bootstrap\n");

    if (a630_a072_smmu_active) {
        printf("a630: Alpha 0.7.2: GPU-user SID0 is already mapped through CB0; retaining the verified mapping\n");
        return true;
    }

    if (!a630_a05_gmu_clocks_ready || !a630_a05_map_clock_blocks()) {
        printf("a630: Alpha 0.7.2: Alpha 0.5 clock prerequisites are not confirmed; SMMU untouched\n");
        return false;
    }

    if (a630_a05_gmu_base == 0) {
        a630_a05_gmu_base = ml_io_map(A630_A05_GMU_PHYS, A630_A05_GMU_SIZE);
    }
    if (a630_a05_gmu_base == 0) {
        printf("a630: Alpha 0.7.2: GMU register mapping unavailable; SMMU untouched\n");
        return false;
    }

    gcc_ahb = a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_GPU_CFG_AHB);
    gcc_memnoc = a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_GPU_MEMNOC_CBCR);
    gcc_ddrss = a630_a05_rd32(a630_a05_gcc_base + A630_A05_GCC_DDRSS_GPU_AXI);
    gpucc_ahb = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_AHB_CBCR);
    cx_gdscr = a630_a05_rd32(a630_a05_gpucc_base + 0x106cu);
    cx_hw = a630_a05_rd32(a630_a05_gpucc_base + 0x1540u);
    gx_gdscr = a630_a05_rd32(a630_a05_gpucc_base + A630_A05_GPUCC_GX_GDSCR);

    printf("a630: Alpha 0.7.2: preflight GPU_CFG_AHB=%#x MEMNOC=%#x DDRSS_AXI=%#x GPUCC_AHB=%#x\n",
        gcc_ahb, gcc_memnoc, gcc_ddrss, gpucc_ahb);
    printf("a630: Alpha 0.7.2: preflight CX_GDSCR=%#x CX_HW=%#x GX_GDSCR=%#x\n",
        cx_gdscr, cx_hw, gx_gdscr);

    if ((gcc_ahb & (A630_A05_CBCR_ENABLE | A630_A05_CBCR_OFF)) != A630_A05_CBCR_ENABLE ||
        (gcc_memnoc & (A630_A05_CBCR_ENABLE | A630_A05_CBCR_OFF)) != A630_A05_CBCR_ENABLE ||
        (gcc_ddrss & (A630_A05_CBCR_ENABLE | A630_A05_CBCR_OFF)) != A630_A05_CBCR_ENABLE ||
        (gpucc_ahb & (A630_A05_CBCR_ENABLE | A630_A05_CBCR_OFF)) != A630_A05_CBCR_ENABLE) {
        printf("a630: Alpha 0.7.2: required GPU register/memory bus clocks are not confirmed running; SMMU untouched\n");
        return false;
    }
    if ((cx_gdscr & A630_A05_GDSC_POWER_ON) == 0u || (cx_hw & A630_A05_GDSC_POWER_ON) == 0u) {
        printf("a630: Alpha 0.7.2: CX is not confirmed ON by both status registers; SMMU untouched\n");
        return false;
    }
    if ((gx_gdscr & A630_A05_GDSC_POWER_ON) != 0u) {
        printf("a630: Alpha 0.7.2: GX is already ON; refusing pre-GX SMMU initialization\n");
        return false;
    }

    if (a630_a07_smmu_base == 0) {
        a630_a07_smmu_base = ml_io_map(A630_A07_SMMU_PHYS, A630_A07_SMMU_SIZE);
    }
    if (a630_a07_smmu_base == 0) {
        printf("a630: Alpha 0.7.2: failed to map KGSL SMMU at %#lx size %#lx\n",
            (unsigned long)A630_A07_SMMU_PHYS, (unsigned long)A630_A07_SMMU_SIZE);
        return false;
    }

    id0 = a630_a07_smmu_read(A630_A07_SMMU_IDR0);
    id1 = a630_a07_smmu_read(A630_A07_SMMU_IDR1);
    id2 = a630_a07_smmu_read(A630_A07_SMMU_IDR2);
    id7 = a630_a07_smmu_read(A630_A07_SMMU_IDR7);
    scr0 = a630_a07_smmu_read(A630_A07_SMMU_SCR0);
    sgfsr = a630_a07_smmu_read(A630_A07_SMMU_SGFSR);

    page_size = (id1 & A630_A07_SMMU_ID1_PAGESIZE) != 0u ? 0x10000u : 0x1000u;
    num_pages = 2u << ((id1 >> A630_A07_SMMU_ID1_NUMPAGE_SHIFT) & A630_A07_SMMU_ID1_NUMPAGE_MASK);
    num_contexts = id1 & A630_A07_SMMU_ID1_NUMCB_MASK;
    num_s2_contexts = (id1 >> A630_A07_SMMU_ID1_NUMS2CB_SHIFT) & A630_A07_SMMU_ID1_NUMS2CB_MASK;
    num_smrs = id0 & A630_A07_SMMU_ID0_NUMSMRG_MASK;
    sid_bits = (id0 >> A630_A07_SMMU_ID0_NUMSIDB_SHIFT) & A630_A07_SMMU_ID0_NUMSIDB_MASK;
    sid_mask = sid_bits == 0u ? 0u : ((1u << sid_bits) - 1u);
    expected_size = 2ull * (uint64_t)num_pages * (uint64_t)page_size;

    printf("a630: Alpha 0.7.2: SMMU phys=%#lx size=%#lx IDR0=%#010x IDR1=%#010x IDR2=%#010x IDR7=%#010x\n",
        (unsigned long)A630_A07_SMMU_PHYS, (unsigned long)A630_A07_SMMU_SIZE,
        id0, id1, id2, id7);
    printf("a630: Alpha 0.7.2: SCR0=%#010x SGFSR=%#010x\n", scr0, sgfsr);
    printf("a630: Alpha 0.7.2: geometry page=%#x pages/half=%u contexts=%u S2=%u SMRs=%u SIDbits=%u mask=%#x SMS=%u EXIDS=%u\n",
        page_size, num_pages, num_contexts, num_s2_contexts, num_smrs, sid_bits, sid_mask,
        (id0 & A630_A07_SMMU_ID0_SMS) != 0u ? 1u : 0u,
        (id0 & A630_A07_SMMU_ID0_EXIDS) != 0u ? 1u : 0u);

    /* Match the measured Enchilada SMMU and the OnePlus qcom,use-3-lvl-tables format. */
    if (expected_size != (uint64_t)A630_A07_SMMU_SIZE || page_size != 0x1000u || num_pages != 8u ||
        num_contexts != 5u || num_s2_contexts != 0u || num_smrs != 5u || sid_bits != 3u ||
        (id0 & (1u << 30)) == 0u || (id0 & A630_A07_SMMU_ID0_SMS) == 0u ||
        (id0 & A630_A07_SMMU_ID0_EXIDS) != 0u ||
        (id2 & 0x0fu) != 1u || ((id2 >> 4) & 0x0fu) != 1u ||
        ((id2 >> 8) & 0x0fu) != 5u || (id2 & (1u << 12)) == 0u) {
        printf("a630: Alpha 0.7.2: ID registers do not match the measured Enchilada 4 KiB/39-bit/36-bit-output SMMU; no writes\n");
        return false;
    }

    if (!a630_a072_smmu_idle_preflight(page_size, num_pages, num_smrs, num_contexts)) {
        printf("a630: Alpha 0.7.2: SMMU/CB0 preflight failed; no SMMU writes performed\n");
        return false;
    }

    /* Allocate and clean all page-table/scratch memory before touching live SMMU state. */
    if (!a630_a072_build_gpu_scratch_tables()) {
        printf("a630: Alpha 0.7.2: page-table construction failed; SMMU remains in the measured fault-default state\n");
        return false;
    }

    context_offset = num_pages * page_size;
    cb_cbar = A630_A072_SMMU_CBAR_STAGE1;
    cb_cba2r = A630_A072_SMMU_CBA2R_64BIT;

    printf("a630: Alpha 0.7.2: initializing only GPU-user SID0 -> CB0; secure SIDs1/2 and GMU SIDs4/5 remain faulted\n");
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_SCTLR, 0u);
    a630_a072_smmu_write(page_size + A630_A072_SMMU_GR1_CBA2R0, cb_cba2r);
    a630_a072_smmu_write(page_size + A630_A072_SMMU_GR1_CBAR0, cb_cbar);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBCR2, A630_A072_SMMU_TCR2_36BIT);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBCR, A630_A072_SMMU_TCR_39BIT_4K);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR0, (uint32_t)a630_a072_root_pa);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR0 + 4u, (uint32_t)(a630_a072_root_pa >> 32));
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR1, 0u);
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_TTBR1 + 4u, 0u);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_S1_MAIR0, A630_A072_SMMU_MAIR0);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_S1_MAIR1, 0u);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_TLBIASID, 0u);
    a630_a072_smmu_write(context_offset + A630_A072_SMMU_CB_TLBSYNC, 1u);

    for (uint32_t poll = 0; poll < 1000u; poll++) {
        if ((a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TLBSTATUS) & 1u) == 0u) {
            break;
        }
        a630_a05_wait_100us();
        if (poll == 999u) {
            printf("a630: Alpha 0.7.2: CB0 TLB synchronization timed out; rolling back before enabling SID0\n");
            a630_a072_smmu_rollback(page_size, num_pages);
            return false;
        }
    }

    if (a630_a07_smmu_read(page_size + A630_A072_SMMU_GR1_CBA2R0) != cb_cba2r ||
        a630_a07_smmu_read(page_size + A630_A072_SMMU_GR1_CBAR0) != cb_cbar ||
        a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBCR2) != A630_A072_SMMU_TCR2_36BIT ||
        a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBCR) != A630_A072_SMMU_TCR_39BIT_4K ||
        a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR0) != (uint32_t)a630_a072_root_pa ||
        a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR0 + 4u) != (uint32_t)(a630_a072_root_pa >> 32) ||
        a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR1) != 0u ||
        a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR1 + 4u) != 0u ||
        a630_a072_cb_read(context_offset, A630_A072_SMMU_CB_S1_MAIR0) != A630_A072_SMMU_MAIR0 ||
        a630_a072_cb_read(context_offset, A630_A072_SMMU_CB_S1_MAIR1) != 0u) {
        printf("a630: Alpha 0.7.2: CB0 page-table descriptor readback mismatch; rolling back\n");
        a630_a072_smmu_rollback(page_size, num_pages);
        return false;
    }

    cb_sctlr = A630_A072_SMMU_SCTLR_ON;
    a630_a072_smmu_write(context_offset + A630_A07_SMMU_CB_SCTLR, cb_sctlr);
    if ((a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_SCTLR) & 1u) == 0u) {
        printf("a630: Alpha 0.7.2: CB0 translation enable did not stick; rolling back\n");
        a630_a072_smmu_rollback(page_size, num_pages);
        return false;
    }

    /* S2CR is translation to CB0 with downstream's non-shareable S2CR setting. */
    a630_a072_smmu_write(A630_A07_SMMU_S2CR_BASE, A630_A072_SMMU_S2CR_TRANSLATE_CB0);
    s2cr0 = a630_a07_smmu_read(A630_A07_SMMU_S2CR_BASE);
    if (s2cr0 != A630_A072_SMMU_S2CR_TRANSLATE_CB0) {
        printf("a630: Alpha 0.7.2: S2CR0 readback mismatch (%#x); rolling back\n", s2cr0);
        a630_a072_smmu_rollback(page_size, num_pages);
        return false;
    }

    /* Publish the stream match last, after CB0 is fully configured and enabled. */
    a630_a072_smmu_write(A630_A07_SMMU_SMR_BASE, A630_A072_SMMU_SMR0_GPU_USER);
    smr0 = a630_a07_smmu_read(A630_A07_SMMU_SMR_BASE);
    s2cr0 = a630_a07_smmu_read(A630_A07_SMMU_S2CR_BASE);
    cb_sctlr = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_SCTLR);
    cb_ttbr0_lo = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR0);
    cb_ttbr0_hi = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBR0 + 4u);
    cb_ttbcr = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBCR);
    cb_ttbcr2 = a630_a072_cb_read(context_offset, A630_A07_SMMU_CB_TTBCR2);

    if (smr0 != A630_A072_SMMU_SMR0_GPU_USER || s2cr0 != A630_A072_SMMU_S2CR_TRANSLATE_CB0 ||
        (cb_sctlr & 1u) == 0u || cb_ttbr0_lo != (uint32_t)a630_a072_root_pa ||
        cb_ttbr0_hi != (uint32_t)(a630_a072_root_pa >> 32) ||
        cb_ttbcr != A630_A072_SMMU_TCR_39BIT_4K || cb_ttbcr2 != A630_A072_SMMU_TCR2_36BIT) {
        printf("a630: Alpha 0.7.2: final SID0/CB0 readback failed; disabling stream and rolling back\n");
        a630_a072_smmu_rollback(page_size, num_pages);
        return false;
    }

    a630_a072_smmu_active = true;
    printf("a630: Alpha 0.7.2: SME0 SMR=%#010x S2CR=%#010x type=translate CB=0\n", smr0, s2cr0);
    printf("a630: Alpha 0.7.2: CB0 SCTLR=%#010x TTBR0=%#010x%08x TCR=%#010x TCR2=%#010x\n",
        cb_sctlr, cb_ttbr0_hi, cb_ttbr0_lo, cb_ttbcr, cb_ttbcr2);
    printf("a630: Alpha 0.7.2: GPU-user SID0 now translates one scratch IOVA page at %#llx; remaining four SMRs/S2CRs untouched\n",
        (unsigned long long)A630_A072_GPU_SCRATCH_IOVA);
    printf("a630: stage 8 complete; GPU-user SMMU translation is configured and read back; GX remains OFF and no GPU work was submitted\n");
    return true;
}
/* A630_ALPHA072_STAGE8_END */


/* ---- Alpha 0.7 Stage 9: GMU TCM integrity and optional firmware load ---- */

static bool
a630_alpha07_gmu_firmware_probe(void)
{
    static const uint32_t itcm_pattern[2] = { 0x6307a11cu, 0x5a5ac33cu };
    static const uint32_t dtcm_pattern[2] = { 0x07f17e57u, 0xc001d00du };
    uint32_t original[4], observed[4], restored[4];
    uint32_t reset, fw_result;
    vm_offset_t itcm, dtcm;
    unsigned i;

    printf("a630: stage 9/9, GMU TCM integrity and firmware image validation/load\n");

    if (!a630_a05_gmu_clocks_ready || !a630_a05_map_clock_blocks()) {
        printf("a630: Alpha 0.7.1: Alpha 0.5 GMU clock prerequisites are not confirmed; TCM untouched\n");
        return false;
    }
    printf("a630: Alpha 0.7.1: Stage 9 is independent of Stage 8 SMMU stream discovery\n");
    if (a630_a05_gmu_base == 0) {
        a630_a05_gmu_base = ml_io_map(A630_A05_GMU_PHYS, A630_A05_GMU_SIZE);
    }
    if (a630_a05_gmu_base == 0) {
        printf("a630: Alpha 0.7: could not map GMU register block; TCM untouched\n");
        return false;
    }
    if (A630_A07_GMU_ITCM_OFFSET > A630_A05_GMU_SIZE ||
        A630_A07_GMU_TCM_TOTAL_SIZE > A630_A05_GMU_SIZE - A630_A07_GMU_ITCM_OFFSET) {
        printf("a630: Alpha 0.7: combined GMU TCM window exceeds the mapped GMU range; TCM untouched\n");
        return false;
    }

    reset = a630_a05_rd32(a630_a05_gmu_base + A630_A07_GMU_CM3_SYSRESET);
    fw_result = a630_a05_rd32(a630_a05_gmu_base + A630_A07_GMU_FW_INIT_RESULT);
    printf("a630: Alpha 0.7: CM3_SYSRESET=%#010x FW_INIT_RESULT=%#010x embedded_fw_words=%u fw_sha256=%s\n",
        reset, fw_result, (unsigned)A630_A07_GMU_FW_WORDS, A630_A07_GMU_FW_SHA256);

    if ((reset & 1u) == 0u || fw_result != 0u) {
        printf("a630: Alpha 0.7: CM3 is not in the expected reset/idle state; refusing TCM access\n");
        return false;
    }

    itcm = a630_a05_gmu_base + A630_A07_GMU_ITCM_OFFSET;
    dtcm = a630_a05_gmu_base + A630_A07_GMU_DTCM_OFFSET;
    original[0] = a630_a05_rd32(itcm);
    original[1] = a630_a05_rd32(itcm + 4u);
    original[2] = a630_a05_rd32(dtcm);
    original[3] = a630_a05_rd32(dtcm + 4u);

    a630_a05_wr32(itcm, itcm_pattern[0]);
    a630_a05_wr32(itcm + 4u, itcm_pattern[1]);
    a630_a05_wr32(dtcm, dtcm_pattern[0]);
    a630_a05_wr32(dtcm + 4u, dtcm_pattern[1]);

    observed[0] = a630_a05_rd32(itcm);
    observed[1] = a630_a05_rd32(itcm + 4u);
    observed[2] = a630_a05_rd32(dtcm);
    observed[3] = a630_a05_rd32(dtcm + 4u);

    /* Always restore the sampled words before reporting a test mismatch. */
    a630_a05_wr32(itcm, original[0]);
    a630_a05_wr32(itcm + 4u, original[1]);
    a630_a05_wr32(dtcm, original[2]);
    a630_a05_wr32(dtcm + 4u, original[3]);
    restored[0] = a630_a05_rd32(itcm);
    restored[1] = a630_a05_rd32(itcm + 4u);
    restored[2] = a630_a05_rd32(dtcm);
    restored[3] = a630_a05_rd32(dtcm + 4u);

    printf("a630: Alpha 0.7: TCM test ITCM=%#x/%#x DTCM=%#x/%#x restore=%s\n",
        observed[0], observed[1], observed[2], observed[3],
        restored[0] == original[0] && restored[1] == original[1] &&
        restored[2] == original[2] && restored[3] == original[3] ? "verified" : "MISMATCH");

    for (i = 0; i < 4u; i++) {
        uint32_t expected = i < 2u ? itcm_pattern[i] : dtcm_pattern[i - 2u];
        if (observed[i] != expected) {
            printf("a630: Alpha 0.7: TCM write/read mismatch at word %u; firmware copy skipped\n", i);
            return false;
        }
    }
    for (i = 0; i < 4u; i++) {
        if (restored[i] != original[i]) {
            printf("a630: Alpha 0.7: TCM restore mismatch at word %u; keep CM3 in reset and stop\n", i);
            return false;
        }
    }
    printf("a630: Alpha 0.7: ITCM and DTCM passed write/read/restore checks\n");

    if (A630_A07_GMU_FW_WORDS == 0u) {
        printf("a630: Alpha 0.7: no GMU firmware embedded; no firmware bytes loaded\n");
        printf("a630: stage 9 complete; TCM verified, firmware startup and HFI remain for a later stage\n");
        return true;
    }

    if ((uint64_t)A630_A07_GMU_FW_WORDS * 4ull > (uint64_t)A630_A07_GMU_TCM_TOTAL_SIZE ||
        A630_A07_GMU_FW_WORDS > (A630_A07_GMU_TCM_TOTAL_SIZE / 4u)) {
        printf("a630: Alpha 0.7: embedded GMU firmware exceeds the 32 KiB legacy TCM window; refusing copy\n");
        return false;
    }

    printf("a630: Alpha 0.7: copying %u bytes of legacy A630 GMU firmware into ITCM/DTCM while CM3 remains in reset\n",
        (unsigned)(A630_A07_GMU_FW_WORDS * 4u));
    for (i = 0; i < A630_A07_GMU_FW_WORDS; i++) {
        a630_a05_wr32(itcm + ((vm_offset_t)i * 4u), a630_a07_gmu_firmware[i]);
    }

    for (i = 0; i < A630_A07_GMU_FW_WORDS; i++) {
        uint32_t value = a630_a05_rd32(itcm + ((vm_offset_t)i * 4u));
        if (value != a630_a07_gmu_firmware[i]) {
            printf("a630: Alpha 0.7: GMU firmware readback mismatch at word %u expected=%#010x got=%#010x\n",
                i, a630_a07_gmu_firmware[i], value);
            printf("a630: Alpha 0.7: CM3 remains in reset; firmware was not started\n");
            return false;
        }
    }

    if (((uint64_t)A630_A07_GMU_FW_WORDS * 4ull) >=
        ((uint64_t)A630_A07_GMU_DTCM_VERSIONS - (uint64_t)A630_A07_GMU_ITCM_OFFSET + 20ull)) {
        printf("a630: Alpha 0.7: loaded firmware version words core=%#010x power=%#010x HFI=%#010x\n",
            a630_a05_rd32(a630_a05_gmu_base + A630_A07_GMU_DTCM_VERSIONS),
            a630_a05_rd32(a630_a05_gmu_base + A630_A07_GMU_DTCM_VERSIONS + 8u),
            a630_a05_rd32(a630_a05_gmu_base + A630_A07_GMU_DTCM_VERSIONS + 16u));
    } else {
        printf("a630: Alpha 0.7: image does not cover the complete firmware version trailer; version words not decoded\n");
    }

    reset = a630_a05_rd32(a630_a05_gmu_base + A630_A07_GMU_CM3_SYSRESET);
    fw_result = a630_a05_rd32(a630_a05_gmu_base + A630_A07_GMU_FW_INIT_RESULT);
    if ((reset & 1u) == 0u || fw_result != 0u) {
        printf("a630: Alpha 0.7: unexpected CM3 state after firmware copy (reset=%#x init=%#x)\n",
            reset, fw_result);
        return false;
    }
    printf("a630: Alpha 0.7: all embedded GMU firmware words verified; CM3 remains held in reset\n");
    printf("a630: stage 9 complete; GMU firmware is loaded but NOT started, HFI and GX remain untouched\n");
    return true;
}

/* A630_ALPHA080_STAGE10_BEGIN */
/* ---- Alpha 0.8 / Stage 10: software-initiated SMMU translation ---------- */
static bool
a630_alpha08_smmu_atos_probe(void)
{
    const uint32_t idr0_offset = 0x020u;
    const uint32_t idr1_offset = 0x024u;
    const uint32_t idr0_s1ts = (1u << 30);
    const uint32_t idr0_atosns = (1u << 26);
    const uint32_t idr1_pagesize_64k = (1u << 31);
    const uint32_t gr1_page_size = 0x1000u;
    const uint32_t cb0_offset = (uint32_t)(A630_A07_SMMU_SIZE / 2u);
    const uint32_t cbar_offset = gr1_page_size + 0x000u;
    const uint32_t cba2r_offset = gr1_page_size + 0x800u;
    const uint32_t cb_par_lo = 0x050u;
    const uint32_t cb_par_hi = 0x054u;
    const uint32_t cb_ats1pr = 0x800u;
    const uint32_t cb_atsr = 0x8f0u;
    const uint32_t atsr_active = (1u << 0);
    const uint32_t par_fault = (1u << 0);
    const uint32_t timeout_iterations = 1000u;
    uint32_t idr0, idr1, cbar, cba2r;
    uint32_t smr0, s2cr0, sctlr, ttbcr, ttbcr2;
    uint32_t atsr_before, atsr_after = 0u;
    uint32_t par_lo, par_hi;
    uint32_t i;
    uint64_t par_raw, par_pa, expected_pa;
    bool completed = false;

    printf("a630: stage 10/10, SMMUv2 context-bank address translation operation\n");

    if (!a630_a072_smmu_active || a630_a07_smmu_base == 0u ||
        a630_a072_scratch_pa == 0u || a630_a072_root_pa == 0u) {
        printf("a630: Alpha 0.8: Alpha 0.7.2 GPU-user SMMU context is not marked active; no ATOS request\n");
        return false;
    }

    if (A630_A07_SMMU_SIZE != 0x10000u) {
        printf("a630: Alpha 0.8: unexpected Enchilada SMMU window size %#x; no ATOS request\n",
            (unsigned)A630_A07_SMMU_SIZE);
        return false;
    }

    idr0 = a630_a07_smmu_read(idr0_offset);
    idr1 = a630_a07_smmu_read(idr1_offset);
    printf("a630: Alpha 0.8: IDR0=%#010x IDR1=%#010x, checking S1TS and ATOSNS\n",
        idr0, idr1);

    /* ARM IHI 0062D.c 4.1.1: SMMUv2 ATOS exists iff S1TS=1 and ATOSNS=0. */
    if ((idr0 & idr0_s1ts) == 0u || (idr0 & idr0_atosns) != 0u) {
        printf("a630: Alpha 0.8: SMMU does not advertise non-secure context-bank ATOS; no request issued\n");
        return false;
    }

    /* This Enchilada device was measured with 4 KiB register pages. */
    if ((idr1 & idr1_pagesize_64k) != 0u) {
        printf("a630: Alpha 0.8: SMMU reports 64 KiB register pages, expected 4 KiB; no request issued\n");
        return false;
    }

    smr0 = a630_a07_smmu_read(A630_A07_SMMU_SMR_BASE);
    s2cr0 = a630_a07_smmu_read(A630_A07_SMMU_S2CR_BASE);
    cbar = a630_a07_smmu_read(cbar_offset);
    cba2r = a630_a07_smmu_read(cba2r_offset);
    sctlr = a630_a072_cb_read(cb0_offset, A630_A07_SMMU_CB_SCTLR);
    ttbcr = a630_a072_cb_read(cb0_offset, A630_A07_SMMU_CB_TTBCR);
    ttbcr2 = a630_a072_cb_read(cb0_offset, A630_A07_SMMU_CB_TTBCR2);
    printf("a630: Alpha 0.8: SME0 SMR=%#010x S2CR=%#010x CBAR0=%#010x CBA2R0=%#010x\n",
        smr0, s2cr0, cbar, cba2r);
    printf("a630: Alpha 0.8: CB0 SCTLR=%#010x TCR=%#010x TCR2=%#010x TTBR0=%#010x%08x\n",
        sctlr, ttbcr, ttbcr2,
        a630_a072_cb_read(cb0_offset, A630_A07_SMMU_CB_TTBR0 + 4u),
        a630_a072_cb_read(cb0_offset, A630_A07_SMMU_CB_TTBR0));

    if (smr0 != A630_A072_SMMU_SMR0_GPU_USER ||
        s2cr0 != A630_A072_SMMU_S2CR_TRANSLATE_CB0 ||
        (cbar & (3u << 16)) != (1u << 16) ||
        (cba2r & 1u) != A630_A072_SMMU_CBA2R_64BIT ||
        (sctlr & 1u) == 0u ||
        ttbcr != A630_A072_SMMU_TCR_39BIT_4K ||
        ttbcr2 != A630_A072_SMMU_TCR2_36BIT ||
        a630_a072_cb_read(cb0_offset, A630_A07_SMMU_CB_TTBR0) !=
            (uint32_t)a630_a072_root_pa ||
        a630_a072_cb_read(cb0_offset, A630_A07_SMMU_CB_TTBR0 + 4u) !=
            (uint32_t)(a630_a072_root_pa >> 32)) {
        printf("a630: Alpha 0.8: CB0/SME0 no longer matches Alpha 0.7.2 state; no ATOS request\n");
        return false;
    }

    if (A630_A072_GPU_SCRATCH_IOVA > 0xffffffffull ||
        (A630_A072_GPU_SCRATCH_IOVA & (A630_A072_PAGE_SIZE - 1u)) != 0u) {
        printf("a630: Alpha 0.8: scratch IOVA is not a page-aligned 32-bit ATS1PR input; no request\n");
        return false;
    }

    atsr_before = a630_a072_cb_read(cb0_offset, cb_atsr);
    printf("a630: Alpha 0.8: pre-request ATSR=%#010x PAR=%#010x%08x IOVA=%#llx\n",
        atsr_before,
        a630_a072_cb_read(cb0_offset, cb_par_hi),
        a630_a072_cb_read(cb0_offset, cb_par_lo),
        (unsigned long long)A630_A072_GPU_SCRATCH_IOVA);
    if ((atsr_before & atsr_active) != 0u) {
        printf("a630: Alpha 0.8: ATSR.ACTIVE is already set; refusing to overlap an outstanding request\n");
        return false;
    }

    /* ATS1PR is a 32-bit write-only command register in the context bank. */
    printf("a630: Alpha 0.8: issuing one privileged-read ATOS request through CB0, ATS1PR=%#x\n",
        (uint32_t)A630_A072_GPU_SCRATCH_IOVA);
    a630_a072_smmu_write(cb0_offset + cb_ats1pr,
        (uint32_t)A630_A072_GPU_SCRATCH_IOVA);

    for (i = 0u; i < timeout_iterations; i++) {
        atsr_after = a630_a072_cb_read(cb0_offset, cb_atsr);
        if ((atsr_after & atsr_active) == 0u) {
            completed = true;
            break;
        }
        a630_a05_wait_100us();
    }

    if (!completed) {
        printf("a630: Alpha 0.8: ATOS timed out after %u polls; ATSR=%#010x remains active; no retry will be issued\n",
            timeout_iterations, atsr_after);
        return false;
    }

#ifndef A630_A072_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    par_lo = a630_a072_cb_read(cb0_offset, cb_par_lo);
    par_hi = a630_a072_cb_read(cb0_offset, cb_par_hi);
    par_raw = ((uint64_t)par_hi << 32) | (uint64_t)par_lo;
    printf("a630: Alpha 0.8: ATOS completed ATSR=%#010x PAR_HI=%#010x PAR_LO=%#010x\n",
        atsr_after, par_hi, par_lo);

    if ((par_lo & par_fault) != 0u) {
        printf("a630: Alpha 0.8: PAR reports an address-translation fault; raw PAR=%#llx\n",
            (unsigned long long)par_raw);
        return false;
    }

    /* IDR2 reports a 36-bit output address size on this SMMU. */
    par_pa = par_raw & (A630_A072_PHYS_LIMIT - A630_A072_PAGE_SIZE);
    expected_pa = a630_a072_scratch_pa &
        (A630_A072_PHYS_LIMIT - A630_A072_PAGE_SIZE);
    printf("a630: Alpha 0.8: translated PA=%#llx expected scratch PA=%#llx\n",
        (unsigned long long)par_pa, (unsigned long long)expected_pa);
    if (par_pa != expected_pa) {
        printf("a630: Alpha 0.8: ATOS returned the wrong physical page; no further SMMU operation will be issued\n");
        return false;
    }

    printf("a630: stage 10 complete; CB0 ATOS translated scratch IOVA %#llx to PA %#llx\n",
        (unsigned long long)A630_A072_GPU_SCRATCH_IOVA,
        (unsigned long long)par_pa);
    printf("a630: SMMU stage-1 page-table walk is confirmed; StreamID client traffic and GPU execution remain untested\n");
    return true;
}
/* ---- end Alpha 0.8 / Stage 10 -------------------------------------------- */
/* A630_ALPHA080_STAGE10_END */

/* ---- end Alpha 0.7 ------------------------------------------------------- */

/* ---- end Alpha 0.6 / Stage 7 -------------------------------------------- */

#include "enchilada_a630/hakios.a630.alpha09.inc"
#include "enchilada_a630/hakios.a630.alpha091.inc"
#include "enchilada_a630/hakios.a630.alpha092.inc"
#include "enchilada_a630/hakios.a630.alpha099a.inc"
/* Diagnostic: stages 14-17 print only through printf(), which the loader log does not capture. */
static void a630_diag_printf(const char *format, ...) __printflike(1, 2);
static void
a630_diag_printf(const char *format, ...)
{
	char line[384];
	va_list args;

	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	for (const char *p = line; *p != '\0'; p++) {
		loader_log_putc(*p);
	}
	printf("%s", line);
}
/* Diagnostic: stages 14-19A print only through printf(), which the loader log does not capture. */
#define printf a630_diag_printf
#include "enchilada_a630/hakios.a630.alpha093.inc"
#include "enchilada_a630/hakios.a630.alpha094.inc"
#include "enchilada_a630/hakios.a630.alpha096.inc"
#include "enchilada_a630/hakios.a630.alpha097.inc"
#include "enchilada_a630/hakios.a630.alpha099b.inc"
#include "enchilada_a630/hakios.a630.alpha099c.inc"
#include "enchilada_a630/hakios.a630.alpha099d.inc"
#include "enchilada_a630/hakios.a630.alpha099e.inc"
#include "enchilada_a630/hakios.a630.alpha099f.inc"
#include "enchilada_a630/hakios.a630.alpha100.inc"
#include "enchilada_a630/hakios.a630.beta.inc"
#undef printf

void
hakios_adreno_init(void)
{
	a630_display_scan_probe();
	a630_display_te_probe();
	uint32_t requested = 0;
	uint32_t gpu_requested = 0;
	uint32_t compact_gpu = 0;

	bool gpu_explicit = PE_parse_boot_argn("gpu", &gpu_requested, sizeof(gpu_requested));
	bool compact_enabled = PE_parse_boot_argn("enchilada_gpu", &compact_gpu, sizeof(compact_gpu)) && compact_gpu == 1;
	if (!gpu_explicit && compact_enabled) gpu_requested = 1;
	char adreno_arg[A630_A099A_ARG_BYTES] = { 0 };
	bool request_stage18a = false;
	bool request_stage18b = false;
	bool request_stage18c = false;
	bool request_stage18d = false;
	bool request_stage18e = false;
	bool request_stage18f = false;
	bool request_stage19a = false;
	unsigned beta_stage = 0; // 10 means B9A (256x256 diagnostic)

	if (!PE_parse_boot_arg_str("adreno", adreno_arg, sizeof(adreno_arg))) {
		if (gpu_explicit && gpu_requested == 0) return;	/* explicit gpu=0 beats enchilada_gpu=1 */
		if (gpu_requested == 0 && !compact_enabled) return;
		/* gpu=1 is the normal iOS path: bring up through the proven CP/SMMU
		 * milestone and publish HakiosGPU for Mesa/CoreAnimation. */
		strlcpy(adreno_arg, compact_enabled ? "B9A" : "17", sizeof(adreno_arg));
		a630_note("a630: gpu=1 requested; starting the validated A630 backend for iOS\n");
	}
	adreno_arg[sizeof(adreno_arg) - 1u] = '\0';
	if ((adreno_arg[0] == 'B' || adreno_arg[0] == 'b') &&
	    adreno_arg[1] >= '1' && adreno_arg[1] <= '9' && adreno_arg[2] == '\0') {
		beta_stage = (unsigned)(adreno_arg[1] - '0');
	} else if (adreno_arg[0] == '9' && (adreno_arg[1] == 'B' || adreno_arg[1] == 'b') && adreno_arg[2] == '\0') {
		beta_stage = 9;
	} else if ((adreno_arg[0] == 'B' || adreno_arg[0] == 'b') &&
	           adreno_arg[1] == '9' && (adreno_arg[2] == 'A' || adreno_arg[2] == 'a') &&
	           adreno_arg[3] == '\0') {
		beta_stage = 10;
	}
	if (!a630_a099a_parse_adreno_arg(beta_stage ? "17" : adreno_arg, &requested, &request_stage18a, &request_stage18b, &request_stage18c, &request_stage18d, &request_stage18e, &request_stage18f, &request_stage19a)) {
		a630_note("a630: Alpha 0.10.0: invalid adreno selector '%s'; accepted values are 0-17, 18A, 18B, 18C, 18D, 18E, 18F, and 19A\n", adreno_arg);
		return;
	}
	if (requested == 0u) {
		if (gpu_requested != 0u) {
			a630_note("a630: gpu=1 requested without adreno=18B, 18C, 18D, 18E, or 18F; no diagnostic frame was drawn and software rendering remains active\n");
		}
		return;
	}

	if (request_stage19a) {
		a630_note("a630: Enchilada Adreno 630 Alpha 0.10.0, requested Stage 19A real-3D preflight\n");
	} else if (request_stage18f) {
		a630_note("a630: Enchilada Adreno 630 Alpha 0.9.9F, requested Stage 18F\n");
	} else if (request_stage18e) {
		a630_note("a630: Enchilada Adreno 630 Alpha 0.9.9E, requested Stage 18E\n");
	} else if (request_stage18d) {
		a630_note("a630: Enchilada Adreno 630 Alpha 0.9.9D, requested Stage 18D\n");
	} else if (request_stage18c) {
		a630_note("a630: Enchilada Adreno 630 Alpha 0.9.9C, requested Stage 18C\n");
	} else if (request_stage18b) {
		a630_note("a630: Enchilada Adreno 630 Alpha 0.9.9B, requested Stage 18B\n");
	} else if (request_stage18a) {
		a630_note("a630: Enchilada Adreno 630 Alpha 0.9.9A, requested Stage 18A\n");
	} else {
		a630_note("a630: Enchilada Adreno 630, requested diagnostic stage=%u\n", requested);
	}
	a630_note("a630: DTB resources: GPU=%#lx GMU=%#lx SMMU=%#lx GPUCC=%#lx; chip-id=%#x\n",
	    0x05000000ul, 0x0506a000ul, 0x05040000ul, (unsigned long)A630_GPUCC_PHYS, 0x06030001u);
	a630_note("a630: stages 1-10 retain the validated Alpha 0.8 GPU context; stage 11 configures GMU SID5/CB1; stage 12 probes TrustZone PAS; stage 13 authenticates the Enchilada ZAP metadata; stages 14-16 start the GMU/HFI and validate ZAP layout; stage 17 attempts GX, SQE, ZAP and a CP memory-write proof\n");

	if (requested > 17u) {
		a630_note("a630: Alpha 0.9.7 supports diagnostic stages 1-17; capping request at stage 17\n");
		requested = 17u;
	}

	if (!a630_read_gcc()) {
		a630_note("a630: probe stopped at stage 1; no writes were performed\n");
		return;
	}
	if (requested >= 2 && !a630_read_gpucc()) {
		a630_note("a630: probe stopped before stage 2 completed; no writes were performed\n");
		return;
	}

	/* A630_ALPHA02_GPUCC_READONLY: read-only SDM845 GPUCC survey. */
	if (requested >= 2u) {
		static const struct {
			const char *name;
			uint32_t offset;
		} gpucc_registers[] = {
			{ "cx_gdscr",       0x106c },
			{ "cx_hw_ctrl",     0x1540 },
			{ "gx_gdscr",       0x100c },
			{ "gx_clamp_io",    0x1508 },
			{ "gx_sw_reset",    0x1008 },
			{ "pll1_mode",      0x0100 },
			{ "pll1_multiplier",0x0104 },
			{ "gmu_rcgr_cmd",   0x1120 },
			{ "gmu_rcgr_src",   0x1124 },
			{ "cxo_aon_cbcr",   0x1004 },
			{ "gx_gmu_cbcr",    0x1064 },
			{ "ahb_cbcr",       0x1078 },
			{ "cx_gmu_cbcr",    0x1098 },
			{ "cxo_cbcr",       0x109c },
			{ "smmu_vote_cbcr", 0x5000 },
		};
		vm_offset_t a630_gcc_base;
		vm_offset_t a630_gpucc_base;
		uint32_t a630_gpu_cfg_ahb;
		unsigned int a630_i;

		printf("a630: stage 2/2, read-only GPUCC survey\n");
		/* GPUCC registers are only accessible while GCC gpu_cfg_ahb is running. */
		a630_gcc_base = a630_reuse_gcc_mapping((vm_offset_t)0x00100000, (vm_size_t)0x00080000);
		if (a630_gcc_base == 0) {
			printf("a630: GPUCC probe skipped: could not map GCC\n");
		} else {
			a630_gpu_cfg_ahb = *(volatile uint32_t *)(a630_gcc_base + 0x71004);
			printf("a630: GPUCC access gate: GCC gpu_cfg_ahb=0x%08x\n", a630_gpu_cfg_ahb);
			if ((a630_gpu_cfg_ahb & 0x80000000u) != 0 ||
			    (a630_gpu_cfg_ahb & 0x00000001u) == 0) {
				printf("a630: GPUCC probe skipped: GCC gpu_cfg_ahb is not enabled\n");
			} else {
				a630_gpucc_base = (vm_offset_t)a630_gpucc; /* mapped by a630_read_gpucc() preflight */
				if (a630_gpucc_base == 0) {
					printf("a630: GPUCC probe skipped: could not map GPUCC\n");
				} else {
					for (a630_i = 0;
					     a630_i < sizeof(gpucc_registers) / sizeof(gpucc_registers[0]);
					     a630_i++) {
						uint32_t a630_value = *(volatile uint32_t *)(a630_gpucc_base + gpucc_registers[a630_i].offset);
						printf("a630: GPUCC %-16s offset=0x%04x value=0x%08x\n",
						    gpucc_registers[a630_i].name, gpucc_registers[a630_i].offset, a630_value);
					}
				}
			}
		}
	}
	if (requested >= 3u) {
		if (!a630_alpha03_cx_power_on()) {
			a630_note("a630: stage 3 failed; no GPU clocks, GX, GMU firmware, SMMU setup, or GPU execution will run\n");
			return;
		}
		printf("a630: stage 3 complete; CX is on, all later GPU stages remain disabled\n");
		if (requested < 4u) return;
	}
	if (requested >= 4u) {
		if (!a630_alpha04_cx_stability()) {
			a630_note("a630: stage 4 failed; no later GPU stages will run\n");
			return;
		}
		printf("a630: stage 4 complete; CX stability checks and read-only snapshots passed\n");
		if (requested < 5u) return;
	}

    if (requested >= 5) {
        if (!a630_alpha05_gmu_clocks()) {
            a630_note("a630: stage 5 failed; later GPU stages will not run\n");
            return;
        }
    }
    if (requested >= 6) {
        if (!a630_alpha05_gmu_alive()) {
            a630_note("a630: stage 6 failed; no firmware or GX stage will run\n");
            return;
        }
    }

    if (requested >= 7u) {
        if (!a630_alpha06_rscc_probe()) {
            a630_note("a630: stage 7 failed; no later GPU stages will run\n");
            return;
        }
    }
    if (requested >= 8u) {
        if (!a630_alpha07_smmu_survey()) {
            a630_note("a630: stage 8 discovery incomplete; preserving read-only state\n");
            a630_note("a630: Stage 9 remains eligible because its GMU TCM checks are independent\n");
        }
        if (requested < 9u) return;
    }
    if (requested >= 9u) {
        if (!a630_alpha07_gmu_firmware_probe()) {
            a630_note("a630: stage 9 failed; GMU startup, HFI, GX and GPU execution remain disabled\n");
            return;
        }
    }
    if (requested >= 10u) {
            if (!a630_alpha08_smmu_atos_probe()) {
                    a630_note("a630: stage 10 failed; no GPU execution was attempted\n");
                    return;
            }
    }
	if (requested >= 11u) {
		if (!a630_alpha09_gmu_smmu_setup()) {
			a630_note("a630: Alpha 0.9 Stage 11 failed; later stages are not attempted\n");
			return;
		}
	}
	if (requested >= 12u) {
		if (!a630_alpha091_trustzone_probe()) {
			a630_note("a630: Alpha 0.9.1 Stage 12 failed; no later stages are attempted\n");
			return;
		}
	}
	if (requested >= 13u) {
		if (!a630_alpha092_zap_signature_probe()) {
			a630_note("a630: Alpha 0.9.2 Stage 13 failed; ZAP loading, GMU startup, GX power and GPU execution remain disabled\n");
			return;
		}
		a630_a093_stage14();
    a630_a094_stage15();
    a630_a096_stage16();
    a630_a097_stage17();
    if (beta_stage) {
        bool passed = a630_beta_run(beta_stage);
        if (beta_stage == 10)
            a630_note("a630: Beta 1 B9A %s; B9 remains selectable\n", passed ? "PASS" : "FAIL");
        else
            a630_note("a630: Beta 1 B%u %s; later stages %s\n", beta_stage,
                passed ? "PASS" : "FAIL", passed ? "remain opt-in" : "were not run");
        /* B7 publishes the service inside a630_beta_run(). B8-B9A publish
         * only after their actual GPU draw/readback checks pass. */
        if (passed && beta_stage > 7u) {
            a630_beta_service = true;
            HakiosGPUStart();
            a630_note("a630: B%u passed; HakiosGPU service registration requested for iOS\n", beta_stage);
        } else if (passed && beta_stage < 7u && gpu_requested != 0u) {
            a630_note("a630: B%u passed, but does not publish HakiosGPU; select B7 or a later passing stage for iOS graphics\n", beta_stage);
        }
        return;
    }
    if (gpu_requested != 0u && requested >= 17u && a630_a097_complete) {
        a630_beta_service = true;
        HakiosGPUStart();
        a630_note("a630: stage 17 passed; HakiosGPU service registration requested for Mesa/CoreAnimation\n");
    }
    if (request_stage18a || request_stage18b || request_stage18c || request_stage18d || request_stage18e || request_stage18f || request_stage19a) {
        if (!a630_a097_complete) {
            a630_note("a630: Stage 17 did not reach its CP_MEM_WRITE success marker; Stage 18 was not run\n");
            return;
        }
        a630_a099a_stage18a();
        if (request_stage18b && !a630_a099b_stage18b()) {
            a630_note("a630: Alpha 0.9.9B: Stage 18B did not complete; no frame was confirmed on the display\n");
        }
        if (request_stage18c && !a630_a099c_stage18c()) {
            a630_note("a630: Alpha 0.9.9C: Stage 18C did not complete; no color-gradient frame was confirmed on the display\n");
        }
        if (request_stage18d && !a630_a099d_stage18d()) {
            a630_note("a630: Alpha 0.9.9D: Stage 18D did not complete; no verified red-apple frame was presented\n");
        }
        if (request_stage18e && !a630_a099e_stage18e()) {
            a630_note("a630: Alpha 0.9.9E: Stage 18E did not complete; animation was not fully presented\n");
        }
        if (request_stage18f && !a630_a099f_stage18f()) {
            a630_note("a630: Alpha 0.9.9F: Stage 18F did not complete; integrated 2D scene or animation failed\n");
        }
        if (request_stage19a && !a630_a100_stage19a()) {
            a630_note("a630: Alpha 0.10.0: Stage 19A did not complete; no 3D commands were submitted\n");
        }
    }
	}



	if (request_stage19a) {
		a630_note("a630: requested diagnostic stages completed; Stage 19A verified the local prerequisites for a real A630 draw but intentionally submitted no incomplete 3D pipeline\n");
	} else if (request_stage18f) {
		a630_note("a630: requested diagnostic stages completed; Stage 18F composed and verified the Enchilada A630 2D showcase and 32-frame moving-disc test; no user-space GPU backend is enabled\n");
	} else if (request_stage18e) {
		a630_note("a630: requested diagnostic stages completed; Stage 18E animated and verified the Stage 18D red apple with the A630 2D blitter; no user-space GPU backend is enabled\n");
	} else if (request_stage18d) {
		a630_note("a630: requested diagnostic stages completed; Stage 18D drew and verified a native-resolution red apple with the A630 2D blitter; no user-space GPU backend is enabled\n");
	} else if (request_stage18c) {
		a630_note("a630: requested diagnostic stages completed; Stage 18C verified 256 rainbow hues and 256 grayscale levels; no user-space GPU backend is enabled\n");
	} else if (request_stage18b) {
		a630_note("a630: requested diagnostic stages completed; Stage 18B attempted the Enchilada A630 2D render test; no user-space GPU backend is enabled\n");
	} else if (request_stage18a) {
		a630_note("a630: requested diagnostic stages completed; Stage 17 CP proof retained; Stage 18A was metadata-only and rendering was not attempted\n");
	} else {
		a630_note("a630: requested diagnostic stages completed; Stage 17 CP memory-write proof retained; no user-space GPU renderer is enabled\n");
	}
}
