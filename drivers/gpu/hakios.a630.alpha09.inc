/*
 * Enchilada Adreno 630 Alpha 0.9, GMU SMMU context.
 *
 * Included by drivers/gpu/hakios.a630.c after its Alpha 0.8 helpers and SMMU
 * mapping have been declared. This deliberately does not start the GMU or GX.
 */
#if !defined(A630_ALPHA09_HOST_TEST) && !defined(A630_ALPHA09_COMPILE_TEST)
#include <kern/clock.h>
#include <mach/vm_param.h>
#include <vm/vm_kern.h>
#include <libkern/libkern.h>
#endif
#include <stdbool.h>
#include <stdint.h>

#ifndef A630_A07_SMMU_SIZE
#error "Alpha 0.9 requires A630_A07_SMMU_SIZE from the Alpha 0.7 SMMU code"
#endif

#ifndef PAGE_SIZE
#error "Alpha 0.9 requires XNU PAGE_SIZE"
#endif

#if !defined(A630_ALPHA09_HOST_TEST)
extern uint64_t kvtophys(vm_offset_t va);
#endif

#define A630_A09_STREAM_ID                 5u
#define A630_A09_SMR_INDEX                 1u
#define A630_A09_CONTEXT_BANK              1u
#define A630_A09_SMMU_PAGE_SIZE            0x1000u
#define A630_A09_STREAM_ID_MASK            0x7u
#define A630_A09_GMU_IOVA                  0x60000000u
#define A630_A09_ASID                      1u
#define A630_A09_PA_MASK                   0x0000000ffffff000ull

#define A630_A09_IDR0                      0x020u
#define A630_A09_IDR1                      0x024u
#define A630_A09_IDR2                      0x028u
#define A630_A09_SMR(n)                    (0x800u + 4u * (n))
#define A630_A09_S2CR(n)                   (0xc00u + 4u * (n))
#define A630_A09_CBAR(n)                   (0x1000u + 4u * (n))
#define A630_A09_CBA2R(n)                  (0x1800u + 4u * (n))

#define A630_A09_CB_SCTLR                  0x000u
#define A630_A09_CB_ACTLR                  0x004u
#define A630_A09_CB_TCR2                   0x010u
#define A630_A09_CB_TTBR0                  0x020u
#define A630_A09_CB_TTBR1                  0x028u
#define A630_A09_CB_TCR                    0x030u
#define A630_A09_CB_MAIR0                  0x038u
#define A630_A09_CB_MAIR1                  0x03cu
#define A630_A09_CB_CONTEXTIDR             0x034u
#define A630_A09_CB_FSR                    0x058u
#define A630_A09_CB_TLBIASID               0x610u
#define A630_A09_CB_TLBSYNC                0x7f0u
#define A630_A09_CB_TLBSTATUS              0x7f4u
#define A630_A09_CB_ATS1PR                 0x800u
#define A630_A09_CB_ATSR                   0x8f0u
#define A630_A09_CB_PAR_LO                 0x050u
#define A630_A09_CB_PAR_HI                 0x054u

#define A630_A09_SMR_VALID                 (1u << 31)
#define A630_A09_S2CR_SHCFG_MASK           (3u << 8)
#define A630_A09_S2CR_FAULT                (2u << 16 | 0xffu)
#define A630_A09_CB_ENABLE                 (1u << 0)
#define A630_A09_TLB_ACTIVE                (1u << 0)
#define A630_A09_ATSR_ACTIVE               (1u << 0)
#define A630_A09_PAR_FAULT                 (1u << 0)

#define A630_A09_PTE_TABLE                 0x3ull
#define A630_A09_PTE_PAGE                  0x3ull
/* Normal non-cacheable, outer-shareable, accessed, not-global, privileged. */
#define A630_A09_PTE_GMU                   ((2ull << 8) | (1ull << 10) | (1ull << 11))
#define A630_A09_TCR_EXPECTED              0x00803519u
#define A630_A09_TCR2_EXPECTED             0x00038011u
#define A630_A09_TLB_TIMEOUT_US            100000u
#define A630_A09_ATOS_TIMEOUT_US           100000u

struct a630_a09_page_set {
	vm_offset_t l1_va;
	vm_offset_t l2_va;
	vm_offset_t l3_va;
	vm_offset_t scratch_va;
	uint64_t l1_pa;
	uint64_t l2_pa;
	uint64_t l3_pa;
	uint64_t scratch_pa;
};

/* Retain these allocations for the lifetime of the kernel. A translation context
 * must never outlive the memory containing its tables. This RAM-only experiment
 * reboots to release them. */
static struct a630_a09_page_set a630_a09_pages;
static bool a630_a09_pages_ready;

static uint32_t __attribute__((noinline))
a630_a09_smmu_read(uint32_t offset)
{
	uint32_t value;
	uintptr_t address = (uintptr_t)a630_a07_smmu_base + offset;
#if defined(__arm64__) || defined(__aarch64__)
	__asm__ volatile("ldr %w0, [%1]" : "=r"(value) : "r"(address) : "memory");
#else
	value = *(volatile uint32_t *)address;
#endif
	return value;
}

static void __attribute__((noinline))
a630_a09_smmu_write(uint32_t offset, uint32_t value)
{
#if defined(A630_ALPHA09_HOST_TEST)
	a630_alpha09_host_mmio_write(offset, value);
#elif defined(__arm64__) || defined(__aarch64__)
	uintptr_t address = (uintptr_t)a630_a07_smmu_base + offset;
	__asm__ volatile("str %w0, [%1]" : : "r"(value), "r"(address) : "memory");
#else
	uintptr_t address = (uintptr_t)a630_a07_smmu_base + offset;
	*(volatile uint32_t *)address = value;
#endif
}

static uint32_t
a630_a09_cb_read(uint32_t cb_base, uint32_t offset)
{
	return a630_a09_smmu_read(cb_base + offset);
}

static void
a630_a09_cb_write(uint32_t cb_base, uint32_t offset, uint32_t value)
{
	a630_a09_smmu_write(cb_base + offset, value);
}

static void
a630_a09_dsb(void)
{
#if defined(__arm64__) || defined(__aarch64__)
	__asm__ volatile("dsb sy" ::: "memory");
#else
	__sync_synchronize();
#endif
}

static void
a630_a09_clean_4k(vm_offset_t address)
{
#if defined(__arm64__) || defined(__aarch64__)
	for (vm_offset_t line = address & ~(vm_offset_t)63u;
	    line < address + A630_A09_SMMU_PAGE_SIZE; line += 64u) {
		__asm__ volatile("dc civac, %0" : : "r"(line) : "memory");
	}
#else
	(void)address;
#endif
	a630_a09_dsb();
}

static void
a630_a09_delay_100us(void)
{
#if !defined(A630_ALPHA09_HOST_TEST)
	delay_for_interval(100, NSEC_PER_USEC);
#else
	__sync_synchronize();
#endif
}

static bool
a630_a09_wait_clear(uint32_t cb_base, uint32_t offset, uint32_t mask, uint32_t timeout_us)
{
	uint32_t elapsed;
	for (elapsed = 0; elapsed < timeout_us; elapsed += 100u) {
		if ((a630_a09_cb_read(cb_base, offset) & mask) == 0) {
			return true;
		}
		a630_a09_delay_100us();
	}
	return (a630_a09_cb_read(cb_base, offset) & mask) == 0;
}

static bool
a630_a09_alloc_page(vm_offset_t *va, uint64_t *pa)
{
	kern_return_t kr;

	if (*va == 0) {
		kr = kmem_alloc(kernel_map, va, PAGE_SIZE,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT);
		if (kr != KERN_SUCCESS) {
			*va = 0;
			printf("a630: Alpha 0.9: kmem_alloc for an SMMU page failed, kr=%d\n", kr);
			return false;
		}
		if (*va == 0) {
			printf("a630: Alpha 0.9: kmem_alloc returned success without an address\n");
			return false;
		}
	}
	*pa = kvtophys(*va);
	if (*pa == 0 || (*pa & (A630_A09_SMMU_PAGE_SIZE - 1u)) != 0 ||
	    (*pa & ~A630_A09_PA_MASK) != 0) {
		printf("a630: Alpha 0.9: SMMU page has an invalid 36-bit PA %#llx\n", (unsigned long long)*pa);
		return false;
	}
	return true;
}

static bool
a630_a09_alloc_tables(void)
{
	if (a630_a09_pages_ready) {
		return true;
	}
	if (PAGE_SIZE < A630_A09_SMMU_PAGE_SIZE) {
		printf("a630: Alpha 0.9: kernel PAGE_SIZE %u is smaller than the SMMU's 4K granule\n",
		    (unsigned)PAGE_SIZE);
		return false;
	}
	if (!a630_a09_alloc_page(&a630_a09_pages.l1_va, &a630_a09_pages.l1_pa) ||
	    !a630_a09_alloc_page(&a630_a09_pages.l2_va, &a630_a09_pages.l2_pa) ||
	    !a630_a09_alloc_page(&a630_a09_pages.l3_va, &a630_a09_pages.l3_pa) ||
	    !a630_a09_alloc_page(&a630_a09_pages.scratch_va, &a630_a09_pages.scratch_pa)) {
		return false;
	}
	bzero((void *)a630_a09_pages.l1_va, PAGE_SIZE);
	bzero((void *)a630_a09_pages.l2_va, PAGE_SIZE);
	bzero((void *)a630_a09_pages.l3_va, PAGE_SIZE);
	bzero((void *)a630_a09_pages.scratch_va, PAGE_SIZE);

	/* 0x60000000: L1 index 1, L2 index 0x100, L3 index 0. */
	((uint64_t *)a630_a09_pages.l1_va)[1] = a630_a09_pages.l2_pa | A630_A09_PTE_TABLE;
	((uint64_t *)a630_a09_pages.l2_va)[0x100] = a630_a09_pages.l3_pa | A630_A09_PTE_TABLE;
	((uint64_t *)a630_a09_pages.l3_va)[0] = a630_a09_pages.scratch_pa |
	    A630_A09_PTE_GMU | A630_A09_PTE_PAGE;

	a630_a09_clean_4k(a630_a09_pages.l3_va);
	a630_a09_clean_4k(a630_a09_pages.l2_va);
	a630_a09_clean_4k(a630_a09_pages.l1_va);
	a630_a09_clean_4k(a630_a09_pages.scratch_va);
	a630_a09_pages_ready = true;
	printf("a630: Alpha 0.9: GMU page tables L1=%#llx L2=%#llx L3=%#llx, IOVA=%#x -> PA=%#llx\n",
	    (unsigned long long)a630_a09_pages.l1_pa,
	    (unsigned long long)a630_a09_pages.l2_pa,
	    (unsigned long long)a630_a09_pages.l3_pa,
	    A630_A09_GMU_IOVA, (unsigned long long)a630_a09_pages.scratch_pa);
	return true;
}

static bool
a630_a09_context_is_empty(uint32_t cb_base)
{
	return a630_a09_cb_read(cb_base, A630_A09_CB_SCTLR) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_ACTLR) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_TCR2) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_TTBR0) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_TTBR0 + 4u) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_TTBR1) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_TTBR1 + 4u) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_TCR) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_CONTEXTIDR) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_MAIR0) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_MAIR1) == 0 &&
	    a630_a09_cb_read(cb_base, A630_A09_CB_FSR) == 0 &&
	    (a630_a09_cb_read(cb_base, A630_A09_CB_TLBSTATUS) & A630_A09_TLB_ACTIVE) == 0 &&
	    (a630_a09_cb_read(cb_base, A630_A09_CB_ATSR) & A630_A09_ATSR_ACTIVE) == 0;
}

static bool
a630_a09_sid5_already_matched(uint32_t num_smrs)
{
	uint32_t i;
	for (i = 0; i < num_smrs; i++) {
		uint32_t smr = a630_a09_smmu_read(A630_A09_SMR(i));
		uint32_t sid, mask;
		if (!(smr & A630_A09_SMR_VALID)) {
			continue;
		}
		sid = smr & A630_A09_STREAM_ID_MASK;
		mask = (smr >> 16) & A630_A09_STREAM_ID_MASK;
		if (((sid ^ A630_A09_STREAM_ID) & ~mask) == 0) {
			printf("a630: Alpha 0.9: SID5 already matches valid SMR%u (raw=%#x), refusing overlap\n", i, smr);
			return true;
		}
	}
	return false;
}

static bool
a630_a09_tlb_sync(uint32_t cb_base)
{
	a630_a09_cb_write(cb_base, A630_A09_CB_TLBIASID, A630_A09_ASID);
	a630_a09_dsb();
	a630_a09_cb_write(cb_base, A630_A09_CB_TLBSYNC, 1u);
	a630_a09_dsb();
	return a630_a09_wait_clear(cb_base, A630_A09_CB_TLBSTATUS,
	    A630_A09_TLB_ACTIVE, A630_A09_TLB_TIMEOUT_US);
}

static bool
a630_a09_atos(uint32_t cb_base, uint32_t iova, uint64_t expected_pa, const char *label)
{
	uint32_t atsr, par_lo, par_hi;
	uint64_t physical;

	atsr = a630_a09_cb_read(cb_base, A630_A09_CB_ATSR);
	if (atsr & A630_A09_ATSR_ACTIVE) {
		printf("a630: Alpha 0.9: %s ATSR already active (%#x), refusing to issue another ATOS\n", label, atsr);
		return false;
	}
	a630_a09_dsb();
	a630_a09_cb_write(cb_base, A630_A09_CB_ATS1PR, iova);
	a630_a09_dsb();
	if (!a630_a09_wait_clear(cb_base, A630_A09_CB_ATSR,
	    A630_A09_ATSR_ACTIVE, A630_A09_ATOS_TIMEOUT_US)) {
		printf("a630: Alpha 0.9: %s ATOS timed out, ATSR=%#x; no retry attempted\n",
		    label, a630_a09_cb_read(cb_base, A630_A09_CB_ATSR));
		return false;
	}
	a630_a09_dsb();
	par_lo = a630_a09_cb_read(cb_base, A630_A09_CB_PAR_LO);
	par_hi = a630_a09_cb_read(cb_base, A630_A09_CB_PAR_HI);
	if (par_lo & A630_A09_PAR_FAULT) {
		printf("a630: Alpha 0.9: %s ATOS returned a translation fault, PAR_HI=%#x PAR_LO=%#x\n",
		    label, par_hi, par_lo);
		return false;
	}
	physical = (((uint64_t)par_hi & 0x0fu) << 32) | (par_lo & 0xfffff000u);
	printf("a630: Alpha 0.9: %s ATOS IOVA=%#x -> PA=%#llx, expected=%#llx\n",
	    label, iova, (unsigned long long)physical, (unsigned long long)expected_pa);
	return physical == expected_pa;
}

static bool
a630_a09_cb0_unchanged(const uint32_t snapshot[10], uint32_t cb0_base)
{
	static const uint32_t offsets[10] = {
		A630_A09_CB_SCTLR, A630_A09_CB_TCR2,
		A630_A09_CB_TTBR0, A630_A09_CB_TTBR0 + 4u,
		A630_A09_CB_TCR, A630_A09_CB_MAIR0, A630_A09_CB_MAIR1,
		A630_A09_CB_TTBR1, A630_A09_CB_TTBR1 + 4u,
		A630_A09_CB_FSR
	};
	uint32_t i;
	for (i = 0; i < 10; i++) {
		if (a630_a09_cb_read(cb0_base, offsets[i]) != snapshot[i]) {
			printf("a630: Alpha 0.9: GPU CB0 changed unexpectedly at offset %#x\n", offsets[i]);
			return false;
		}
	}
	return true;
}

static bool
a630_a09_gpu_global_unchanged(uint32_t smr0, uint32_t s2cr0, uint32_t cbar0, uint32_t cba2r0)
{
	if (a630_a09_smmu_read(A630_A09_SMR(0)) != smr0 ||
	    a630_a09_smmu_read(A630_A09_S2CR(0)) != s2cr0 ||
	    a630_a09_smmu_read(A630_A09_CBAR(0)) != cbar0 ||
	    a630_a09_smmu_read(A630_A09_CBA2R(0)) != cba2r0) {
		printf("a630: Alpha 0.9: GPU SID0 global SMMU routing changed unexpectedly\n");
		return false;
	}
	return true;
}

static void
a630_a09_rollback(uint32_t cb1_base)
{
	bool synced;
	/* Remove the stream match before disabling its context. */
	a630_a09_smmu_write(A630_A09_SMR(A630_A09_SMR_INDEX), 0);
	a630_a09_dsb();
	a630_a09_smmu_write(A630_A09_S2CR(A630_A09_SMR_INDEX), A630_A09_S2CR_FAULT);
	a630_a09_cb_write(cb1_base, A630_A09_CB_SCTLR, 0);
	a630_a09_dsb();
	synced = a630_a09_tlb_sync(cb1_base);
	if (!synced) {
		printf("a630: Alpha 0.9: rollback TLB sync timed out; CB1 remains disabled and its page-table pages are retained\n");
		return;
	}
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR0, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR0 + 4u, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR1, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR1 + 4u, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TCR, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TCR2, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_MAIR0, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_MAIR1, 0);
	a630_a09_smmu_write(A630_A09_CBAR(A630_A09_CONTEXT_BANK), 0);
	a630_a09_smmu_write(A630_A09_CBA2R(A630_A09_CONTEXT_BANK), 0);
	a630_a09_dsb();
	printf("a630: Alpha 0.9: SID5/CB1 setup rolled back; CB0 was not modified\n");
}

static bool
a630_alpha09_gmu_smmu_setup(void)
{
	const uint32_t smmu_half = A630_A07_SMMU_SIZE / 2u;
	const uint32_t cb0_base = smmu_half;
	const uint32_t cb1_base = smmu_half + A630_A09_SMMU_PAGE_SIZE;
	uint32_t idr0, idr1, idr2, num_smrs, num_cbs, sid_bits;
	uint32_t smr0, s2cr0, cbar0, cba2r0;
	uint32_t smr1, s2cr1, cbar1, cba2r1;
	uint32_t cb0_sctlr, cb0_tcr, cb0_tcr2, cb0_mair0, cb0_mair1;
	uint32_t cb1_sctlr, cb1_tcr, cb1_tcr2, cb1_mair0, cb1_mair1;
	uint32_t cb0_snapshot[10];
	uint32_t cb0_ttbr0_lo, cb0_ttbr0_hi;
	uint64_t cb0_ttbr0_pa;
	uint32_t expected_s2cr1;
	uint64_t ttbr0;
	bool context_touched = false;

	printf("a630: Alpha 0.9: Stage 11, configure GMU SID5 through SMR1 to independent CB1\n");
	printf("a630: Alpha 0.9: GPU remains SID0/CB0; no firmware, HFI, GX power-up or GPU commands\n");

	if ((uintptr_t)a630_a07_smmu_base == 0) {
		printf("a630: Alpha 0.9: SMMU mapping is absent; Stage 8 must complete first\n");
		return false;
	}
	idr0 = a630_a09_smmu_read(A630_A09_IDR0);
	idr1 = a630_a09_smmu_read(A630_A09_IDR1);
	idr2 = a630_a09_smmu_read(A630_A09_IDR2);
	num_smrs = idr0 & 0xffu;
	sid_bits = (idr0 >> 9) & 0x0fu;
	num_cbs = idr1 & 0xffu;
	if ((idr0 & (1u << 30)) == 0 || (idr0 & (1u << 26)) != 0 || sid_bits != 3u ||
	    (idr1 & (1u << 31)) != 0 || ((idr1 >> 28) & 7u) != 2u ||
	    num_smrs != 5u || num_cbs != 5u ||
	    idr2 != 0x00007511u || 2u * (2u << ((idr1 >> 28) & 7u)) * 0x1000u != A630_A07_SMMU_SIZE) {
		printf("a630: Alpha 0.9: SMMU capabilities do not match the verified SDM845 profile: IDR0=%#x IDR1=%#x IDR2=%#x SIDbits=%u\n",
		    idr0, idr1, idr2, sid_bits);
		return false;
	}

	smr0 = a630_a09_smmu_read(A630_A09_SMR(0));
	s2cr0 = a630_a09_smmu_read(A630_A09_S2CR(0));
	cbar0 = a630_a09_smmu_read(A630_A09_CBAR(0));
	cba2r0 = a630_a09_smmu_read(A630_A09_CBA2R(0));
	if (smr0 != 0x80000000u || s2cr0 != 0x00000300u ||
	    cbar0 != 0x0001f300u || cba2r0 != 1u) {
		printf("a630: Alpha 0.9: GPU SID0/CB0 baseline differs from Alpha 0.8: SMR0=%#x S2CR0=%#x CBAR0=%#x CBA2R0=%#x\n",
		    smr0, s2cr0, cbar0, cba2r0);
		return false;
	}
	if (a630_a09_sid5_already_matched(num_smrs)) {
		return false;
	}

	smr1 = a630_a09_smmu_read(A630_A09_SMR(A630_A09_SMR_INDEX));
	s2cr1 = a630_a09_smmu_read(A630_A09_S2CR(A630_A09_SMR_INDEX));
	cbar1 = a630_a09_smmu_read(A630_A09_CBAR(A630_A09_CONTEXT_BANK));
	cba2r1 = a630_a09_smmu_read(A630_A09_CBA2R(A630_A09_CONTEXT_BANK));
	if (smr1 != 0 || s2cr1 != A630_A09_S2CR_FAULT || cbar1 != 0 || cba2r1 != 0 ||
	    !a630_a09_context_is_empty(cb1_base)) {
		printf("a630: Alpha 0.9: SMR1/S2CR1 or CB1 is not in its expected unused state: SMR1=%#x S2CR1=%#x CBAR1=%#x CBA2R1=%#x\n",
		    smr1, s2cr1, cbar1, cba2r1);
		return false;
	}

	cb0_sctlr = a630_a09_cb_read(cb0_base, A630_A09_CB_SCTLR);
	cb0_tcr = a630_a09_cb_read(cb0_base, A630_A09_CB_TCR);
	cb0_tcr2 = a630_a09_cb_read(cb0_base, A630_A09_CB_TCR2);
	cb0_mair0 = a630_a09_cb_read(cb0_base, A630_A09_CB_MAIR0);
	cb0_mair1 = a630_a09_cb_read(cb0_base, A630_A09_CB_MAIR1);
	cb0_ttbr0_lo = a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR0);
	cb0_ttbr0_hi = a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR0 + 4u);
	cb0_ttbr0_pa = ((uint64_t)cb0_ttbr0_hi << 32) | cb0_ttbr0_lo;
	a630_note("a630: Alpha 0.9: CB0 TTBR0 physical address=%#llx (36-bit limit=%#llx)\n",
	    (unsigned long long)cb0_ttbr0_pa, (unsigned long long)A630_A09_PA_MASK);

        printf("a630: Alpha 0.9: CB0 extra registers: "
            "MAIR1=%#x TTBR1_HI=%#x TTBR1_LO=%#x FSR=%#x TLBSTATUS=%#x\n",
            cb0_mair1,
            a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR1 + 4u),
            a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR1),
            a630_a09_cb_read(cb0_base, A630_A09_CB_FSR),
            a630_a09_cb_read(cb0_base, A630_A09_CB_TLBSTATUS));

	if (cb0_sctlr != 0x00c01127u || cb0_tcr != A630_A09_TCR_EXPECTED ||
	    cb0_tcr2 != A630_A09_TCR2_EXPECTED || cb0_mair0 != 0xf404ff44u ||
	    cb0_mair1 != 0 || cb0_ttbr0_pa == 0 ||
	    (cb0_ttbr0_pa & ~A630_A09_PA_MASK) != 0 ||
	    a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR1) != 0 ||
	    a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR1 + 4u) != 0 ||
	    (a630_a09_cb_read(cb0_base, A630_A09_CB_FSR) & ~0x00000600u) != 0 ||
	    (a630_a09_cb_read(cb0_base, A630_A09_CB_TLBSTATUS) & A630_A09_TLB_ACTIVE) != 0) {
		printf("a630: Alpha 0.9: CB0 does not hold the known-good AArch64 39-bit/4K context: SCTLR=%#x TCR=%#x TCR2=%#x MAIR0=%#x TTBR0=%08x:%08x\n",
		    cb0_sctlr, cb0_tcr, cb0_tcr2, cb0_mair0, cb0_ttbr0_hi, cb0_ttbr0_lo);
		return false;
	}
	cb0_snapshot[0] = cb0_sctlr;
	cb0_snapshot[1] = cb0_tcr2;
	cb0_snapshot[2] = cb0_ttbr0_lo;
	cb0_snapshot[3] = cb0_ttbr0_hi;
	cb0_snapshot[4] = cb0_tcr;
	cb0_snapshot[5] = cb0_mair0;
	cb0_snapshot[6] = cb0_mair1;
	cb0_snapshot[7] = a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR1);
	cb0_snapshot[8] = a630_a09_cb_read(cb0_base, A630_A09_CB_TTBR1 + 4u);
	cb0_snapshot[9] = a630_a09_cb_read(cb0_base, A630_A09_CB_FSR);

	if (!a630_a09_alloc_tables()) {
		return false;
	}
	/* Revalidate the reserved slot after allocation and immediately before MMIO programming. */
	if (!a630_a09_gpu_global_unchanged(smr0, s2cr0, cbar0, cba2r0) ||
	    a630_a09_smmu_read(A630_A09_SMR(A630_A09_SMR_INDEX)) != 0 ||
	    a630_a09_smmu_read(A630_A09_S2CR(A630_A09_SMR_INDEX)) != A630_A09_S2CR_FAULT ||
	    a630_a09_smmu_read(A630_A09_CBAR(A630_A09_CONTEXT_BANK)) != 0 ||
	    a630_a09_smmu_read(A630_A09_CBA2R(A630_A09_CONTEXT_BANK)) != 0 ||
	    !a630_a09_context_is_empty(cb1_base)) {
		printf("a630: Alpha 0.9: SMMU reservation changed after allocation; refusing to program CB1\n");
		return false;
	}
	ttbr0 = a630_a09_pages.l1_pa | ((uint64_t)A630_A09_ASID << 48);
	expected_s2cr1 = (s2cr0 & A630_A09_S2CR_SHCFG_MASK) | A630_A09_CONTEXT_BANK;

	/* ARM/Linux ordering: disable, CBA2R, CBAR, TCR2/TCR, TTBRs, MAIR, TLB sync, enable. */
	a630_a09_cb_write(cb1_base, A630_A09_CB_SCTLR, 0);
	a630_a09_smmu_write(A630_A09_CBA2R(A630_A09_CONTEXT_BANK), cba2r0);
	a630_a09_smmu_write(A630_A09_CBAR(A630_A09_CONTEXT_BANK), cbar0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TCR2, cb0_tcr2);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TCR, cb0_tcr);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR0, (uint32_t)ttbr0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR0 + 4u, (uint32_t)(ttbr0 >> 32));
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR1, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_TTBR1 + 4u, 0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_MAIR0, cb0_mair0);
	a630_a09_cb_write(cb1_base, A630_A09_CB_MAIR1, cb0_mair1);
	a630_a09_dsb();
	context_touched = true;

	if (a630_a09_smmu_read(A630_A09_CBA2R(A630_A09_CONTEXT_BANK)) != cba2r0 ||
	    a630_a09_smmu_read(A630_A09_CBAR(A630_A09_CONTEXT_BANK)) != cbar0 ||
	    a630_a09_cb_read(cb1_base, A630_A09_CB_TCR2) != cb0_tcr2 ||
	    a630_a09_cb_read(cb1_base, A630_A09_CB_TCR) != cb0_tcr ||
	    a630_a09_cb_read(cb1_base, A630_A09_CB_TTBR0) != (uint32_t)ttbr0 ||
	    a630_a09_cb_read(cb1_base, A630_A09_CB_TTBR0 + 4u) != (uint32_t)(ttbr0 >> 32) ||
	    a630_a09_cb_read(cb1_base, A630_A09_CB_MAIR0) != cb0_mair0 ||
	    a630_a09_cb_read(cb1_base, A630_A09_CB_MAIR1) != cb0_mair1) {
		printf("a630: Alpha 0.9: CB1 context programming readback failed\n");
		goto rollback;
	}
	if (!a630_a09_tlb_sync(cb1_base)) {
		printf("a630: Alpha 0.9: CB1 TLB synchronization timed out\n");
		goto rollback;
	}
	a630_a09_cb_write(cb1_base, A630_A09_CB_SCTLR, cb0_sctlr);
	a630_a09_dsb();
	cb1_sctlr = a630_a09_cb_read(cb1_base, A630_A09_CB_SCTLR);
	cb1_tcr = a630_a09_cb_read(cb1_base, A630_A09_CB_TCR);
	cb1_tcr2 = a630_a09_cb_read(cb1_base, A630_A09_CB_TCR2);
	cb1_mair0 = a630_a09_cb_read(cb1_base, A630_A09_CB_MAIR0);
	cb1_mair1 = a630_a09_cb_read(cb1_base, A630_A09_CB_MAIR1);
	if (cb1_sctlr != cb0_sctlr || cb1_tcr != cb0_tcr ||
	    cb1_tcr2 != cb0_tcr2 || cb1_mair0 != cb0_mair0 || cb1_mair1 != cb0_mair1) {
		printf("a630: Alpha 0.9: CB1 did not enable with the copied CB0 translation attributes\n");
		goto rollback;
	}

	if (!a630_a09_atos(cb1_base, A630_A09_GMU_IOVA, a630_a09_pages.scratch_pa, "GMU CB1")) {
		goto rollback;
	}

	/* Route the GMU's SID only after its context and translation have passed. */
	a630_a09_smmu_write(A630_A09_S2CR(A630_A09_SMR_INDEX), expected_s2cr1);
	a630_a09_dsb();
	a630_a09_smmu_write(A630_A09_SMR(A630_A09_SMR_INDEX),
	    A630_A09_SMR_VALID | A630_A09_STREAM_ID);
	a630_a09_dsb();
	if (a630_a09_smmu_read(A630_A09_S2CR(A630_A09_SMR_INDEX)) != expected_s2cr1 ||
	    a630_a09_smmu_read(A630_A09_SMR(A630_A09_SMR_INDEX)) !=
	    (A630_A09_SMR_VALID | A630_A09_STREAM_ID)) {
		printf("a630: Alpha 0.9: SID5 stream routing failed readback, S2CR1=%#x SMR1=%#x\n",
		    a630_a09_smmu_read(A630_A09_S2CR(A630_A09_SMR_INDEX)),
		    a630_a09_smmu_read(A630_A09_SMR(A630_A09_SMR_INDEX)));
		goto rollback;
	}

	if (!a630_a09_cb0_unchanged(cb0_snapshot, cb0_base) ||
	    !a630_a09_gpu_global_unchanged(smr0, s2cr0, cbar0, cba2r0)) {
		goto rollback;
	}
	printf("a630: Alpha 0.9: CB1 ATOS and SID5->CB1 readback passed; SID0->CB0 remains unchanged\n");
	printf("a630: Alpha 0.9: GMU stream mapping is configured, but no GMU-originated transaction has occurred\n");
	printf("a630: Stage 11 complete; GMU firmware and GX remain OFF\n");
	return true;

rollback:
	if (context_touched) {
		a630_a09_rollback(cb1_base);
	}
	return false;
}
