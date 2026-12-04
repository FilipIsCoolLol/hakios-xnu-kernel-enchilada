/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.3, Stage 14.
 *
 * 14A: allocate GMU-visible buffers and install them in the existing SID5/CB1
 *      SMMUv2 context. The SMR/S2CR stream assignment is verified, not replaced.
 * 14B: load the embedded legacy 32 KiB A630 GMU image into ITCM/DTCM and read
 *      all 8192 words back.
 * 14C: configure the A630 RSCC/PDC path, prepare HFI memory/register pointers,
 *      release the GMU Cortex-M3, and verify its firmware init result.
 *
 * HFI_CTRL_INIT is intentionally left clear. HFI queue exchange and GX power
 *      belong to later substages. No GPU command is submitted here.
 *
 * Hardware assumptions are checked at runtime: CX and GMU support clocks on,
 * GX off, CM3 held in reset, SMMU SID5 -> CB1 already configured by Stage 11.
 */
#ifndef HAKIOS_A630_ALPHA093_INC
#define HAKIOS_A630_ALPHA093_INC

#if !defined(A630_ALPHA093_COMPILE_TEST)
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#endif

#include "hakios.a630.gmu.inc"

#ifndef A630_A093_PAGE_SIZE
#define A630_A093_PAGE_SIZE PAGE_SIZE
#endif

#define A630_A093_GCC_PA                  0x00100000u
#define A630_A093_GPUCC_PA                0x05090000u
#define A630_A093_GMU_PA                  0x0506a000u
#define A630_A093_SMMU_PA                 0x05040000u
#define A630_A093_RSCC_PA                 0x0508d000u
#define A630_A093_PDC_PA                  0x0b280000u
#define A630_A093_PDC_SEQ_PA              0x0b480000u

#define A630_A093_GCC_SIZE                0x001f0000u
#define A630_A093_GPUCC_SIZE              0x00009000u
#define A630_A093_GMU_SIZE                0x00030000u
#define A630_A093_SMMU_SIZE               0x00010000u
#define A630_A093_RSCC_SIZE               0x00002000u
#define A630_A093_PDC_SIZE                0x00010000u
#define A630_A093_PDC_SEQ_SIZE            0x00001000u

#define A630_A093_GCC_GPU_CFG_AHB          0x071004u
#define A630_A093_GCC_GPU_MEMNOC           0x07100cu
#define A630_A093_GCC_GPU_SNOC             0x071018u
#define A630_A093_GCC_DDRSS_GPU_AXI        0x044038u

#define A630_A093_GPUCC_CX_GDSCR           0x0106cu
#define A630_A093_GPUCC_GX_GDSCR           0x0100cu
#define A630_A093_GPUCC_CX_GMU_CBCR        0x01098u
#define A630_A093_GPUCC_AHB_CBCR           0x01078u
#define A630_A093_GPUCC_CXO_CBCR           0x0109cu
#define A630_A093_GPUCC_GX_CBCR            0x01064u
#define A630_A093_POWER_ON                 (1u << 31)
#define A630_A093_CBCR_ENABLE               (1u << 0)
#define A630_A093_CBCR_OFF                  (1u << 31)

#define A630_A093_GMU_WORD(n)              (4u * (n))
#define A630_A093_GMU_ITCM                 A630_A093_GMU_WORD(0x0c00)
#define A630_A093_GMU_DTCM                 A630_A093_GMU_WORD(0x1c00)
#define A630_A093_GMU_DTCM_VERSION         A630_A093_GMU_WORD(0x1c00u + 0x0ff8u)
#define A630_A093_GMU_CM3_SYSRESET         A630_A093_GMU_WORD(0x5000)
#define A630_A093_GMU_CM3_BOOT_CONFIG      A630_A093_GMU_WORD(0x5001)
#define A630_A093_GMU_CM3_FW_INIT_RESULT   A630_A093_GMU_WORD(0x501c)
#define A630_A093_GMU_CM3_CFG              A630_A093_GMU_WORD(0x502d)
#define A630_A093_GMU_SPTPRAC_STATUS       A630_A093_GMU_WORD(0x50d0)
#define A630_A093_GMU_RPMH_POWER_STATE     A630_A093_GMU_WORD(0x50ec)
#define A630_A093_GMU_PWR_COL_INTER_FRAME  A630_A093_GMU_WORD(0x50c0)
#define A630_A093_GMU_RPMH_CTRL            A630_A093_GMU_WORD(0x50e8)
#define A630_A093_GMU_PWR_COL_CP_MSG       A630_A093_GMU_WORD(0x5100)
#define A630_A093_GMU_PWR_COL_CP_RESP      A630_A093_GMU_WORD(0x5101)
#define A630_A093_GMU_HFI_SFR_ADDR         A630_A093_GMU_WORD(0x5182)
#define A630_A093_GMU_HFI_QTBL_INFO        A630_A093_GMU_WORD(0x5184)
#define A630_A093_GMU_HFI_QTBL_ADDR        A630_A093_GMU_WORD(0x5185)
#define A630_A093_GMU_HFI_CTRL_INIT        A630_A093_GMU_WORD(0x5186)
#define A630_A093_GMU_HFI_CTRL_STATUS      A630_A093_GMU_WORD(0x5180)
#define A630_A093_GMU_HFI_VERSION          A630_A093_GMU_WORD(0x5181)
#define A630_A093_GMU_GMU2HOST_INTR_CLR    A630_A093_GMU_WORD(0x5191)
#define A630_A093_GMU_GMU2HOST_INTR_INFO   A630_A093_GMU_WORD(0x5192)
#define A630_A093_GMU_HOST2GMU_INTR_SET    A630_A093_GMU_WORD(0x5194)
#define A630_A093_GMU_GENERAL_7            A630_A093_GMU_WORD(0x51cc)
#define A630_A093_GMU_SYS_BUS_CONFIG       A630_A093_GMU_WORD(0x4c0f)
#define A630_A093_GMU_ICACHE_CONFIG        A630_A093_GMU_WORD(0x4c00)
#define A630_A093_GMU_DCACHE_CONFIG        A630_A093_GMU_WORD(0x4c01)
#define A630_A093_GMU_AHB_FENCE_RANGE0     A630_A093_GMU_WORD(0x9311)
#define A630_A093_GMU_RSCC_CONTROL_REQ     A630_A093_GMU_WORD(0x9307)
#define A630_A093_GMU_RSCC_CONTROL_ACK     A630_A093_GMU_WORD(0x9308)
#define A630_A093_GMU_AO_HOST_INTERRUPT    A630_A093_GMU_WORD(0x9305)
#define A630_A093_GMU_AHB_FENCE_STATUS     A630_A093_GMU_WORD(0x9313)

#define A630_A093_GMU_FW_MAX               0x8000u
#define A630_A093_GMU_STARTED_OLD          0xbabefaceu
#define A630_A093_GMU_FAILED_OLD           0xbaddfaceu
#define A630_A093_GMU_STARTED_MASK         0x1ffu
#define A630_A093_GMU_STARTED_NEW          0x100u
#define A630_A093_GMU_OLD_FW_VERSION       0x20010004u
#define A630_A093_GMU_RPMH_CTRL_ALL        0x0f11u
#define A630_A093_GMU_AHB_FENCE_VALUE      ((1u << 31) | (0xau << 18) | 0xa0u)
#define A630_A093_GMU_PWR_COL_VALUE        0x09c40400u

#define A630_A093_SMMU_SMR(n)              (0x0800u + 4u * (n))
#define A630_A093_SMMU_S2CR(n)             (0x0c00u + 4u * (n))
#define A630_A093_SMMU_CBAR(n)             (4u * (n))
#define A630_A093_SMMU_CBA2R(n)            (0x0800u + 4u * (n))
#define A630_A093_SMMU_CB_BASE             0x8000u
#define A630_A093_SMMU_PAGE_SIZE              0x1000u
#define A630_A093_SMMU_CB_STRIDE              0x1000u
#define A630_A093_SMMU_CB_SCTLR            0x000u
#define A630_A093_SMMU_CB_TCR2             0x010u
#define A630_A093_SMMU_CB_TTBR0            0x020u
#define A630_A093_SMMU_CB_TTBR1            0x028u
#define A630_A093_SMMU_CB_TCR              0x030u
#define A630_A093_SMMU_CB_MAIR0            0x038u
#define A630_A093_SMMU_CB_MAIR1            0x03cu
#define A630_A093_SMMU_CB_PAR              0x050u
#define A630_A093_SMMU_CB_FSR              0x058u
#define A630_A093_SMMU_CB_ATS1PR           0x800u
#define A630_A093_SMMU_CB_ATSR             0x8f0u
#define A630_A093_SMMU_CB_ATSR_ACTIVE      1u
#define A630_A093_SMMU_CB_TLBIASID         0x610u
#define A630_A093_SMMU_CB_TLBSYNC          0x7f0u
#define A630_A093_SMMU_CB_TLBSTATUS        0x7f4u
#define A630_A093_SMMU_ATOS_SCRATCH_IOVA   0x60000000ull
#define A630_A093_GMU_SID                  5u
#define A630_A093_GMU_SMR_INDEX            1u
#define A630_A093_GMU_CB                   1u
#define A630_A093_SMMU_CBAR_STAGE1         0x0001f300u
#define A630_A093_SMMU_CBA2R_64BIT         0x00000001u
#define A630_A093_SMMU_TCR2                0x00038011u
#define A630_A093_SMMU_TCR                 0x00803519u
#define A630_A093_SMMU_MAIR0               0xf404ff44u
#define A630_A093_SMMU_SCTLR               0x00c01127u
#define A630_A093_SMMU_FSR_CLEAR           0xc00001feu
#define A630_A093_PTE_TABLE                3ull
#define A630_A093_PTE_PAGE                 3ull
#define A630_A093_PTE_GMU                  ((2ull << 8) | (1ull << 10) | (1ull << 11))
#define A630_A093_PTE_ADDRESS              0x0000fffffffff000ull

#define A630_A093_GMU_DUMMY_IOVA           0x60000000ull
#define A630_A093_GMU_DEBUG_IOVA           0x60001000ull
#define A630_A093_GMU_DEBUG_SIZE           0x00004000u
#define A630_A093_GMU_LOG_IOVA             0x60005000ull
#define A630_A093_GMU_LOG_SIZE             0x00004000u
#define A630_A093_GMU_HFI_IOVA             0x60009000ull
#define A630_A093_GMU_HFI_SIZE             0x00004000u
#define A630_A093_GMU_QUEUE_COUNT          3u
#define A630_A093_GMU_QUEUE_WORDS          1024u

#define A630_A093_RSCC_RSC_STATUS0         (4u * 0x004u)
#define A630_A093_RSCC_PDC_SLAVE_ID         (4u * 0x00bu)
#define A630_A093_RSCC_SEQ_BUSY             (4u * 0x101u)
#define A630_A093_RSCC_SEQ_MEM0             (4u * 0x180u)
#define A630_A093_RSCC_PDC_SEQ_START        (4u * 0x008u)
#define A630_A093_RSCC_PDC_MATCH_LO         (4u * 0x009u)
#define A630_A093_RSCC_PDC_MATCH_HI         (4u * 0x00au)
#define A630_A093_RSCC_HIDDEN_TCS_ADDR      (4u * 0x00du)
#define A630_A093_RSCC_HIDDEN_TCS_DATA      (4u * 0x00eu)
#define A630_A093_RSCC_OVERRIDE_START       (4u * 0x100u)
#define A630_A093_RSCC_ASLEEP               (1u << 16)

#define A630_A093_PDC_GPU_ENABLE             (4u * 0x1140u)
#define A630_A093_PDC_GPU_SEQ_START          (4u * 0x1148u)
#define A630_A093_PDC_TCS1                    (4u * 0x1572u)
#define A630_A093_PDC_TCS3                    (4u * 0x15d6u)
#define A630_A093_PDC_TCS_ENABLE_BANK         4u
#define A630_A093_PDC_TCS_WAIT_BANK           8u
#define A630_A093_PDC_TCS_CMD(n)              (12u + 16u * (n))
#define A630_A093_PDC_GFX_ADDRESS             0x30080u

struct a630_a093_hfi_queue {
    uint32_t status, start, type, words, message_words, unused[5], read, write;
};
struct a630_a093_hfi_table {
    uint32_t version, words, first_queue, queue_words, queues, active_queues;
    struct a630_a093_hfi_queue queue[17];
};

struct a630_a093_buffer {
    uint64_t iova;
    uint32_t size;
    uint32_t alloc_size;
    vm_offset_t va;
    uint64_t pa;
};

static vm_offset_t a630_a093_gcc, a630_a093_gpucc, a630_a093_gmu;
static vm_offset_t a630_a093_smmu, a630_a093_rscc, a630_a093_pdc, a630_a093_pdc_seq;
static vm_offset_t a630_a093_pt_l1_va, a630_a093_pt_l2_va, a630_a093_pt_l3_va;
static uint64_t a630_a093_pt_l1_pa, a630_a093_pt_l2_pa, a630_a093_pt_l3_pa;
static struct a630_a093_buffer a630_a093_dummy, a630_a093_debug, a630_a093_log, a630_a093_hfi;
static bool a630_a093_space_ready, a630_a093_firmware_loaded, a630_a093_gmu_running;

static uint32_t
 a630_a093_read(vm_offset_t base, uint32_t offset)
{
    return *(volatile uint32_t *)(uintptr_t)(base + offset);
}

static void
 a630_a093_write(vm_offset_t base, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)(base + offset) = value;
}

static void
 a630_a093_barrier(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

static void
 a630_a093_cache_clean(vm_offset_t va, vm_size_t size)
{
#if !defined(A630_ALPHA093_HOST_TEST)
    vm_offset_t line;
    for (line = va & ~(vm_offset_t)63u; line < va + size; line += 64u) {
        __asm__ volatile("dc civac, %0" : : "r"(line) : "memory");
    }
#endif
    a630_a093_barrier();
}

static bool
 a630_a093_alloc_contig(vm_size_t size, vm_offset_t *va_out, uint64_t *pa_out)
{
    vm_offset_t va = 0;
    kern_return_t kr;
    if (size == 0 || (size & (PAGE_SIZE - 1u)) != 0u) {
        return false;
    }
    kr = kmem_alloc_contig(kernel_map, &va, size, PAGE_SIZE - 1u, 0, 0,
        KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT);
    if (kr != KERN_SUCCESS || va == 0) {
        printf("a630: Alpha 0.9.3: contiguous allocation failed, size=%llu kr=%d\n",
            (unsigned long long)size, kr);
        return false;
    }
    *va_out = va;
    *pa_out = kvtophys(va);
    if (*pa_out == 0 || (*pa_out & (PAGE_SIZE - 1u)) != 0u) {
        printf("a630: Alpha 0.9.3: allocation has invalid PA %#llx\n", (unsigned long long)*pa_out);
        return false;
    }
    for (vm_size_t off = 0; off < size; off += PAGE_SIZE) {
        if (kvtophys(va + off) != *pa_out + off) {
            printf("a630: Alpha 0.9.3: allocation is not physically contiguous at +%#llx\n",
                (unsigned long long)off);
            return false;
        }
    }
    return true;
}

static bool
a630_a093_alloc_buffer(struct a630_a093_buffer *b, uint64_t iova,
    uint32_t alloc_size, uint32_t mapped_size)
{
    if (b == 0 || alloc_size == 0 || mapped_size == 0 || mapped_size > alloc_size ||
        (iova & (A630_A093_SMMU_PAGE_SIZE - 1u)) != 0u ||
        (mapped_size & (A630_A093_SMMU_PAGE_SIZE - 1u)) != 0u) {
        printf("a630: Alpha 0.9.3: invalid GMU buffer layout iova=%#llx alloc=%#x mapped=%#x\n",
            (unsigned long long)iova, alloc_size, mapped_size);
        return false;
    }
    if (!a630_a093_alloc_contig(alloc_size, &b->va, &b->pa)) {
        return false;
    }
    if ((b->pa & (A630_A093_SMMU_PAGE_SIZE - 1u)) != 0u) {
        printf("a630: Alpha 0.9.3: GMU buffer PA is not SMMU-page aligned: %#llx\n",
            (unsigned long long)b->pa);
        return false;
    }
    b->iova = iova;
    b->size = mapped_size;
    b->alloc_size = alloc_size;
    a630_a093_cache_clean(b->va, alloc_size);
    printf("a630: Alpha 0.9.3: GMU buffer IOVA=%#llx PA=%#llx alloc=%#x mapped=%#x\n",
        (unsigned long long)b->iova, (unsigned long long)b->pa,
        b->alloc_size, b->size);
    return true;
}

static bool
 a630_a093_map_pt_page(uint64_t *root, uint64_t *l2, uint64_t *l3,
    uint64_t iova, uint64_t pa)
{
    uint32_t l1i = (uint32_t)((iova >> 30) & 0x1ffu);
    uint32_t l2i = (uint32_t)((iova >> 21) & 0x1ffu);
    uint32_t l3i = (uint32_t)((iova >> 12) & 0x1ffu);
    root[l1i] = a630_a093_pt_l2_pa | A630_A093_PTE_TABLE;
    l2[l2i] = a630_a093_pt_l3_pa | A630_A093_PTE_TABLE;
    l3[l3i] = (pa & A630_A093_PTE_ADDRESS) | A630_A093_PTE_GMU | A630_A093_PTE_PAGE;
    return true;
}

static bool
 a630_a093_map_buffer_pages(uint64_t *root, uint64_t *l2, uint64_t *l3,
    const struct a630_a093_buffer *b)
{
    uint32_t off;
    if (b == 0 || b->size == 0 || (b->size & (A630_A093_SMMU_PAGE_SIZE - 1u)) != 0u || (b->iova & (A630_A093_SMMU_PAGE_SIZE - 1u)) != 0u || (b->pa & (A630_A093_SMMU_PAGE_SIZE - 1u)) != 0u) {
        return false;
    }

    for (off = 0; off < b->size; off += A630_A093_SMMU_PAGE_SIZE) {
        if (!a630_a093_map_pt_page(root, l2, l3, b->iova + off, b->pa + off)) {
            return false;
        }
    }
    return true;
}

static bool
 a630_a093_smmu_preflight(void)
{
    uint32_t smr, s2cr, idr0, idr1;
    /* Reuse the KGSL SMMU mapping established by the earlier stages. */
    a630_a093_smmu = a630_a07_smmu_base;
    if (a630_a093_smmu == 0) {
        printf("a630: Alpha 0.9.3: cannot map KGSL SMMU\n");
        return false;
    }
    idr0 = a630_a093_read(a630_a093_smmu, 0x20u);
    idr1 = a630_a093_read(a630_a093_smmu, 0x24u);
    smr = a630_a093_read(a630_a093_smmu, A630_A093_SMMU_SMR(A630_A093_GMU_SMR_INDEX));
    s2cr = a630_a093_read(a630_a093_smmu, A630_A093_SMMU_S2CR(A630_A093_GMU_SMR_INDEX));
    printf("a630: Alpha 0.9.3: SMMU IDR0=%#x IDR1=%#x SMR1=%#x S2CR1=%#x\n",
        idr0, idr1, smr, s2cr);
    if (idr0 != 0x48016605u || idr1 != 0x20008005u ||
        (smr & 0x80007fffu) != (0x80000000u | A630_A093_GMU_SID) ||
        (s2cr & 0x000300ffu) != A630_A093_GMU_CB) {
        printf("a630: Alpha 0.9.3: SID5 -> CB1 preflight mismatch; refusing to reprogram SMMU\n");
        return false;
    }
    return true;
}

static bool
 a630_a093_install_cb1(void)
{
    uint32_t cb = A630_A093_SMMU_CB_BASE + A630_A093_GMU_CB * A630_A093_SMMU_CB_STRIDE;
    uint64_t root_pa, root_ttbr0;
    uint32_t tstatus;
    uint64_t *root, *l2, *l3;

    if (!a630_a093_alloc_contig(PAGE_SIZE, &a630_a093_pt_l1_va, &a630_a093_pt_l1_pa) ||
        !a630_a093_alloc_contig(PAGE_SIZE, &a630_a093_pt_l2_va, &a630_a093_pt_l2_pa) ||
        !a630_a093_alloc_contig(PAGE_SIZE, &a630_a093_pt_l3_va, &a630_a093_pt_l3_pa)) {
        return false;
    }
    root = (uint64_t *)(uintptr_t)a630_a093_pt_l1_va;
    l2 = (uint64_t *)(uintptr_t)a630_a093_pt_l2_va;
    l3 = (uint64_t *)(uintptr_t)a630_a093_pt_l3_va;
    root_pa = a630_a093_pt_l1_pa;
    /* SMMUv2 uses TTBR0[63:48] for the context-bank ASID when TCR2.AS is set. */
    root_ttbr0 = root_pa | ((uint64_t)A630_A093_GMU_CB << 48);

    if (!a630_a093_map_buffer_pages(root, l2, l3, &a630_a093_dummy) ||
        !a630_a093_map_buffer_pages(root, l2, l3, &a630_a093_debug) ||
        !a630_a093_map_buffer_pages(root, l2, l3, &a630_a093_log) ||
        !a630_a093_map_buffer_pages(root, l2, l3, &a630_a093_hfi)) {
        return false;
    }
    a630_a093_cache_clean(a630_a093_pt_l1_va, PAGE_SIZE);
    a630_a093_cache_clean(a630_a093_pt_l2_va, PAGE_SIZE);
    a630_a093_cache_clean(a630_a093_pt_l3_va, PAGE_SIZE);

    /* SID5 -> CB1 was installed and read back in Stage 11. Keep that mapping. */
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_SCTLR, 0);
    a630_a093_write(a630_a093_smmu, 0x1000u + A630_A093_SMMU_CBA2R(A630_A093_GMU_CB),
        A630_A093_SMMU_CBA2R_64BIT);
    a630_a093_write(a630_a093_smmu, 0x1000u + A630_A093_SMMU_CBAR(A630_A093_GMU_CB),
        A630_A093_SMMU_CBAR_STAGE1);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TCR2, A630_A093_SMMU_TCR2);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TCR, A630_A093_SMMU_TCR);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TTBR0, (uint32_t)root_ttbr0);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TTBR0 + 4u, (uint32_t)(root_ttbr0 >> 32));
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TTBR1, 0);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TTBR1 + 4u, 0);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_MAIR0, A630_A093_SMMU_MAIR0);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_MAIR1, 0);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_FSR, A630_A093_SMMU_FSR_CLEAR);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TLBIASID, A630_A093_GMU_CB);
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_TLBSYNC, 1);
    a630_a093_barrier();
    for (uint32_t i = 0; i < 1000u; i++) {
        tstatus = a630_a093_read(a630_a093_smmu, cb + A630_A093_SMMU_CB_TLBSTATUS);
        if ((tstatus & 1u) == 0u) break;
        delay_for_interval(10u, NSEC_PER_USEC);
    }
    if (tstatus & 1u) {
        printf("a630: Alpha 0.9.3: CB1 TLB sync timed out, status=%#x\n", tstatus);
        return false;
    }
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_SCTLR, A630_A093_SMMU_SCTLR);
    a630_a093_barrier();
    if (a630_a093_read(a630_a093_smmu, cb + A630_A093_SMMU_CB_SCTLR) != A630_A093_SMMU_SCTLR ||
        a630_a093_read(a630_a093_smmu, cb + A630_A093_SMMU_CB_TTBR0) != (uint32_t)root_ttbr0 ||
        a630_a093_read(a630_a093_smmu, cb + A630_A093_SMMU_CB_TTBR0 + 4u) != (uint32_t)(root_ttbr0 >> 32)) {
        printf("a630: Alpha 0.9.3: CB1 register readback mismatch\n");
        return false;
    }
    printf("a630: Alpha 0.9.3: CB1 installed, TTBR0=%#llx, 13 GMU pages mapped; SID5->CB1 unchanged\n",
        (unsigned long long)root_ttbr0);
    return true;
}


static bool
 a630_a093_atos(uint64_t iova, uint64_t expected_pa)
{
    uint32_t cb = A630_A093_SMMU_CB_BASE + A630_A093_GMU_CB * A630_A093_SMMU_CB_STRIDE;
    uint32_t status = 0, par_lo, par_hi;
    uint64_t actual_pa;
    a630_a093_write(a630_a093_smmu, cb + A630_A093_SMMU_CB_ATS1PR, (uint32_t)iova);
    a630_a093_barrier();
    for (uint32_t i = 0; i < 1000u; i++) {
        status = a630_a093_read(a630_a093_smmu, cb + A630_A093_SMMU_CB_ATSR);
        if ((status & A630_A093_SMMU_CB_ATSR_ACTIVE) == 0u) break;
        delay_for_interval(10u, NSEC_PER_USEC);
    }
    if ((status & A630_A093_SMMU_CB_ATSR_ACTIVE) != 0u) {
        printf("a630: Alpha 0.9.3: CB1 ATOS timeout for IOVA=%#llx status=%#x\n",
            (unsigned long long)iova, status);
        return false;
    }
    par_lo = a630_a093_read(a630_a093_smmu, cb + A630_A093_SMMU_CB_PAR);
    par_hi = a630_a093_read(a630_a093_smmu, cb + A630_A093_SMMU_CB_PAR + 4u);
    if ((par_lo & 1u) != 0u) {
        printf("a630: Alpha 0.9.3: CB1 ATOS translation fault for IOVA=%#llx PAR=%#x:%#x\n",
            (unsigned long long)iova, par_hi, par_lo);
        return false;
    }
    actual_pa = ((uint64_t)(par_hi & 0x0fu) << 32) | (par_lo & 0xfffff000u);
    if (actual_pa != (expected_pa & 0x0000fffffffff000ull)) {
        printf("a630: Alpha 0.9.3: CB1 ATOS mismatch IOVA=%#llx -> PA=%#llx expected=%#llx\n",
            (unsigned long long)iova, (unsigned long long)actual_pa, (unsigned long long)expected_pa);
        return false;
    }
    printf("a630: Alpha 0.9.3: CPU-issued CB1 ATOS IOVA=%#llx -> PA=%#llx confirmed\n",
        (unsigned long long)iova, (unsigned long long)actual_pa);
    return true;
}

static bool
 a630_a093_verify_buffer_atos(const struct a630_a093_buffer *b)
{
    if (!a630_a093_atos(b->iova, b->pa)) return false;
    if (b->size > A630_A093_SMMU_PAGE_SIZE &&
        !a630_a093_atos(b->iova + b->size - A630_A093_SMMU_PAGE_SIZE, b->pa + b->size - A630_A093_SMMU_PAGE_SIZE)) return false;
    return true;
}

static bool
 a630_a093_stage14a(void)
{
    if (a630_a093_space_ready) return true;
    /* Reuse mappings created by the earlier validated Alpha stages. */
    a630_a093_gcc = a630_a05_gcc_base;
    a630_a093_gpucc = a630_a05_gpucc_base;
    a630_a093_gmu = a630_a05_gmu_base;
    if (!a630_a093_gcc || !a630_a093_gpucc || !a630_a093_gmu) {
        printf("a630: Alpha 0.9.3: required GCC/GPUCC/GMU mapping failed\n");
        return false;
    }
    if ((a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_CX_GDSCR) & A630_A093_POWER_ON) == 0u ||
        (a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR) & A630_A093_POWER_ON) != 0u ||
        (a630_a093_read(a630_a093_gcc, A630_A093_GCC_GPU_CFG_AHB) & A630_A093_CBCR_ENABLE) == 0u ||
        (a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_AHB_CBCR) & A630_A093_CBCR_ENABLE) == 0u ||
        (a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_CXO_CBCR) & A630_A093_CBCR_ENABLE) == 0u ||
        (a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_CX_GMU_CBCR) & A630_A093_CBCR_ENABLE) == 0u) {
        printf("a630: Alpha 0.9.3: CX/GMU-clock preflight failed or GX is already on; refusing Stage 14\n");
        return false;
    }
    if ((a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET) & 1u) == 0u) {
        printf("a630: Alpha 0.9.3: GMU CM3 is not held in reset; refusing firmware overwrite\n");
        return false;
    }
    if (!a630_a093_smmu_preflight()) return false;

    if (!a630_a093_alloc_buffer(&a630_a093_dummy, A630_A093_GMU_DUMMY_IOVA, PAGE_SIZE, A630_A093_SMMU_PAGE_SIZE) ||
        !a630_a093_alloc_buffer(&a630_a093_debug, A630_A093_GMU_DEBUG_IOVA, A630_A093_GMU_DEBUG_SIZE, A630_A093_GMU_DEBUG_SIZE) ||
        !a630_a093_alloc_buffer(&a630_a093_log, A630_A093_GMU_LOG_IOVA, A630_A093_GMU_LOG_SIZE, A630_A093_GMU_LOG_SIZE) ||
        !a630_a093_alloc_buffer(&a630_a093_hfi, A630_A093_GMU_HFI_IOVA, A630_A093_GMU_HFI_SIZE, A630_A093_GMU_HFI_SIZE)) {
        printf("a630: Alpha 0.9.3: GMU buffer allocation failed\n");
        return false;
    }
    if (!a630_a093_install_cb1()) return false;
    /* CPU-issued ATOS proves these CB1 translations; it is not GMU-originated DMA. */
    if (!a630_a093_verify_buffer_atos(&a630_a093_dummy) ||
        !a630_a093_verify_buffer_atos(&a630_a093_debug) ||
        !a630_a093_verify_buffer_atos(&a630_a093_log) ||
        !a630_a093_verify_buffer_atos(&a630_a093_hfi)) {
        printf("a630: Alpha 0.9.3: Stage 14A ATOS verification failed; firmware will not be loaded\n");
        return false;
    }
    a630_a093_space_ready = true;
    printf("a630: Alpha 0.9.3: Stage 14A complete; 13 GMU pages mapped and CB1 ATOS verified\n");
    return true;
}

static bool
 a630_a093_stage14b(void)
{
    uint32_t words, bad = 0, first_bad = 0;
    if (!a630_a093_space_ready || a630_a093_gmu == 0) return false;
    if (a630_a093_firmware_loaded) return true;
    if (sizeof(a630_a093_gmu_firmware) != A630_A093_GMU_FW_MAX) {
        printf("a630: Alpha 0.9.3: embedded GMU firmware size mismatch: %llu\n",
            (unsigned long long)sizeof(a630_a093_gmu_firmware));
        return false;
    }
    {
        uint32_t current_init = a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_FW_INIT_RESULT);
        if ((a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET) & 1u) == 0u ||
            current_init == A630_A093_GMU_STARTED_OLD ||
            (current_init != A630_A093_GMU_STARTED_OLD &&
             (current_init & A630_A093_GMU_STARTED_MASK) == A630_A093_GMU_STARTED_NEW)) {
            printf("a630: Alpha 0.9.3: unsafe GMU state before firmware load, init_result=%#x\n", current_init);
            return false;
        }
    }
    words = (uint32_t)(sizeof(a630_a093_gmu_firmware) / sizeof(uint32_t));
    printf("a630: Alpha 0.9.3: Stage 14B, loading %u words (%u bytes) into legacy A630 ITCM/DTCM\n",
        words, (unsigned)sizeof(a630_a093_gmu_firmware));
    for (uint32_t i = 0; i < words; i++) {
        uint32_t word;
        memcpy(&word, a630_a093_gmu_firmware + 4u * i, sizeof(word));
        a630_a093_write(a630_a093_gmu, A630_A093_GMU_ITCM + 4u * i, word);
    }
    a630_a093_barrier();
    for (uint32_t i = 0; i < words; i++) {
        uint32_t expected;
        memcpy(&expected, a630_a093_gmu_firmware + 4u * i, sizeof(expected));
        if (a630_a093_read(a630_a093_gmu, A630_A093_GMU_ITCM + 4u * i) != expected) {
            if (bad == 0u) first_bad = i;
            bad++;
        }
    }
    if (bad != 0u) {
        printf("a630: Alpha 0.9.3: GMU firmware readback failed, bad_words=%u first=%u got=%#x\n",
            bad, first_bad, a630_a093_read(a630_a093_gmu, A630_A093_GMU_ITCM + 4u * first_bad));
        return false;
    }
    a630_a093_firmware_loaded = true;
    printf("a630: Alpha 0.9.3: Stage 14B complete; all %u GMU firmware words read back correctly\n", words);
    printf("a630: Alpha 0.9.3: GMU core version word=%#x\n",
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_DTCM_VERSION));
    return true;
}

static uint32_t
 a630_a093_hfi_queue_at(uint32_t n)
{
    uint32_t header = (uint32_t)((sizeof(struct a630_a093_hfi_table) + 15u) & ~15u);
    return header + 4096u * n;
}

static bool
 a630_a093_prepare_hfi_table(void)
{
    static const uint8_t priorities[A630_A093_GMU_QUEUE_COUNT] = { 10u, 10u, 40u };
    static const uint8_t queue_ids[A630_A093_GMU_QUEUE_COUNT] = { 0u, 4u, 5u };
    struct a630_a093_hfi_table *table;
    if (a630_a093_hfi.va == 0 || a630_a093_hfi.size < 0x4000u) return false;
    table = (struct a630_a093_hfi_table *)(uintptr_t)a630_a093_hfi.va;
    memset(table, 0, a630_a093_hfi.size);
    table->words = (uint32_t)(sizeof(*table) / 4u);
    table->first_queue = 6u;
    table->queue_words = (uint32_t)(sizeof(struct a630_a093_hfi_queue) / 4u);
    table->queues = A630_A093_GMU_QUEUE_COUNT;
    table->active_queues = A630_A093_GMU_QUEUE_COUNT;
    for (uint32_t i = 0; i < A630_A093_GMU_QUEUE_COUNT; i++) {
        table->queue[i].start = (uint32_t)(A630_A093_GMU_HFI_IOVA + a630_a093_hfi_queue_at(i));
        table->queue[i].type = (uint32_t)queue_ids[i] | ((uint32_t)priorities[i] << 8);
        table->queue[i].words = A630_A093_GMU_QUEUE_WORDS;
        table->queue[i].unused[1] = 1u;
        table->queue[i].unused[2] = 1u;
        table->queue[i].unused[3] = 1u;
        table->queue[i].status = 1u;
    }
    a630_a093_cache_clean(a630_a093_hfi.va, a630_a093_hfi.size);
    printf("a630: Alpha 0.9.3: HFI table prepared at IOVA=%#llx, queues=%u, HFI_CTRL_INIT remains 0\n",
        (unsigned long long)A630_A093_GMU_HFI_IOVA, A630_A093_GMU_QUEUE_COUNT);
    return true;
}

static void
 a630_a093_rscc_init(void)
{
    static const uint32_t seq[5] = {
        0xa7a506a0u, 0xa1e6a6e7u, 0xa2e081e1u, 0xe9a982e2u, 0x0020e8a8u
    };
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_RSC_STATUS0, 1u << 24);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_PDC_SLAVE_ID, 1u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_HIDDEN_TCS_DATA, 0u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_HIDDEN_TCS_ADDR, 0u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_HIDDEN_TCS_DATA + 8u, 0u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_HIDDEN_TCS_ADDR + 8u, 0u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_HIDDEN_TCS_DATA + 16u, 0x80000000u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_HIDDEN_TCS_ADDR + 16u, 0u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_OVERRIDE_START, 0u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_PDC_SEQ_START, 0x4520u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_PDC_MATCH_LO, 0x4510u);
    a630_a093_write(a630_a093_rscc, A630_A093_RSCC_PDC_MATCH_HI, 0x4514u);
    for (uint32_t i = 0; i < 5u; i++) {
        a630_a093_write(a630_a093_rscc, A630_A093_RSCC_SEQ_MEM0 + 4u * i, seq[i]);
    }
    a630_a093_barrier();
    printf("a630: Alpha 0.9.3: RSCC A630 sequencer configured, status=%#x busy=%#x\n",
        a630_a093_read(a630_a093_rscc, A630_A093_RSCC_RSC_STATUS0),
        a630_a093_read(a630_a093_rscc, A630_A093_RSCC_SEQ_BUSY));
}

static void
 a630_a093_pdc_tcs(uint32_t ctl, const uint32_t data[3])
{
    static const uint32_t addr[3] = { 0x30010u, 0x30000u, A630_A093_PDC_GFX_ADDRESS };
    a630_a093_write(a630_a093_pdc, ctl + A630_A093_PDC_TCS_ENABLE_BANK, 7u);
    a630_a093_write(a630_a093_pdc, ctl + A630_A093_PDC_TCS_WAIT_BANK, 0u);
    a630_a093_write(a630_a093_pdc, ctl, 0u);
    for (uint32_t i = 0; i < 3u; i++) {
        uint32_t at = ctl + A630_A093_PDC_TCS_CMD(i);
        a630_a093_write(a630_a093_pdc, at, 0x10108u);
        a630_a093_write(a630_a093_pdc, at + 4u, addr[i]);
        a630_a093_write(a630_a093_pdc, at + 8u, data[i]);
    }
}

static bool
 a630_a093_pdc_init(void)
{
    static const uint32_t seq[5] = {
        0xfebea1e1u, 0xa5a4a3a2u, 0x8382a6e0u, 0xbce3e284u, 0x002081fcu
    };
    static const uint32_t sleep_data[3] = { 1u, 0u, 0u };
    static const uint32_t wake_data[3] = { 2u, 3u, 3u };
    a630_a093_pdc = ml_io_map(A630_A093_PDC_PA, A630_A093_PDC_SIZE);
    a630_a093_pdc_seq = ml_io_map(A630_A093_PDC_SEQ_PA, A630_A093_PDC_SEQ_SIZE);
    if (!a630_a093_pdc || !a630_a093_pdc_seq) {
        printf("a630: Alpha 0.9.3: PDC/PDC-sequencer mapping failed\n");
        return false;
    }
    printf("a630: Alpha 0.9.3: PDC preflight enable=%#x seq_start=%#x TCS1=%#x TCS3=%#x\n",
        a630_a093_read(a630_a093_pdc, A630_A093_PDC_GPU_ENABLE),
        a630_a093_read(a630_a093_pdc, A630_A093_PDC_GPU_SEQ_START),
        a630_a093_read(a630_a093_pdc, A630_A093_PDC_TCS1),
        a630_a093_read(a630_a093_pdc, A630_A093_PDC_TCS3));
    for (uint32_t i = 0; i < 5u; i++) {
        a630_a093_write(a630_a093_pdc_seq, 4u * i, seq[i]);
    }
    a630_a093_pdc_tcs(A630_A093_PDC_TCS1, sleep_data);
    a630_a093_pdc_tcs(A630_A093_PDC_TCS3, wake_data);
    a630_a093_write(a630_a093_pdc, A630_A093_PDC_GPU_SEQ_START, 0u);
    a630_a093_write(a630_a093_pdc, A630_A093_PDC_GPU_ENABLE, 0x80000001u);
    a630_a093_barrier();
    if (a630_a093_read(a630_a093_pdc, A630_A093_PDC_GPU_ENABLE) != 0x80000001u ||
        a630_a093_read(a630_a093_pdc_seq, 0) != seq[0]) {
        printf("a630: Alpha 0.9.3: PDC sequence readback failed\n");
        return false;
    }
    printf("a630: Alpha 0.9.3: SDM845 A630 PDC sequences configured and read back\n");
    return true;
}

static bool
 a630_a093_rscc_wake_if_needed(void)
{
    uint32_t status = a630_a093_read(a630_a093_rscc, A630_A093_RSCC_RSC_STATUS0);
    if ((status & A630_A093_RSCC_ASLEEP) == 0u) return true;
    printf("a630: Alpha 0.9.3: RSCC is asleep; requesting GMU channel ownership\n");
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_RSCC_CONTROL_REQ, 2u);
    for (uint32_t i = 0; i < 1000u; i++) {
        uint32_t ack = a630_a093_read(a630_a093_gmu, A630_A093_GMU_RSCC_CONTROL_ACK);
        uint32_t busy = a630_a093_read(a630_a093_rscc, A630_A093_RSCC_SEQ_BUSY);
        if ((ack & 2u) == 2u && busy == 0u) {
            a630_a093_write(a630_a093_gmu, A630_A093_GMU_RSCC_CONTROL_REQ, 0u);
            printf("a630: Alpha 0.9.3: RSCC channel ownership acquired\n");
            return true;
        }
        delay_for_interval(100u, NSEC_PER_USEC);
    }
    printf("a630: Alpha 0.9.3: RSCC wake timed out, ack=%#x busy=%#x\n",
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_RSCC_CONTROL_ACK),
        a630_a093_read(a630_a093_rscc, A630_A093_RSCC_SEQ_BUSY));
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_RSCC_CONTROL_REQ, 0u);
    return false;
}

static uint32_t
 a630_a093_gmu_chipid(void)
{
    /* Enchilada DTB reports 0x06030001. Linux packs minor/patch into GMU format. */
    const uint32_t dt_chipid = 0x06030001u;
    uint32_t id = dt_chipid & 0xffff0000u;
    id |= (dt_chipid << 4) & 0x0000f000u;
    id |= (dt_chipid << 8) & 0x00000f00u;
    return id;
}

static bool
 a630_a093_stage14c(void)
{
    uint32_t version, wanted, mask, result = 0;
    uint32_t chipid = a630_a093_gmu_chipid();
    uint32_t cb1 = A630_A093_SMMU_CB_BASE + A630_A093_GMU_CB * A630_A093_SMMU_CB_STRIDE;
    uint64_t started_at, elapsed_ns;
    uint32_t timeout_ms = 500u;
    if (!a630_a093_firmware_loaded || !a630_a093_space_ready) return false;
    (void)PE_parse_boot_argn("adreno_14_ms", &timeout_ms, sizeof(timeout_ms));
    if (timeout_ms < 50u || timeout_ms > 2000u) timeout_ms = 500u;
    (void)PE_parse_boot_argn("adreno_14_chipid", &chipid, sizeof(chipid));

    /* RSCC is a subwindow of GMU, at GMU + 0x23000. */
    if (a630_a093_gmu == 0u ||
        A630_A093_RSCC_PA < A630_A093_GMU_PA ||
        (A630_A093_RSCC_PA - A630_A093_GMU_PA) > A630_A093_GMU_SIZE ||
        A630_A093_RSCC_SIZE > A630_A093_GMU_SIZE -
            (A630_A093_RSCC_PA - A630_A093_GMU_PA)) {
        printf("a630: Alpha 0.9.3: RSCC window is outside the mapped GMU range\n");
        return false;
    }
    a630_a093_rscc = a630_a093_gmu +
        (A630_A093_RSCC_PA - A630_A093_GMU_PA);
    if (!a630_a093_rscc) return false;
    if (!a630_a093_prepare_hfi_table()) return false;
    if (!a630_a093_rscc_wake_if_needed()) return false;
    a630_a093_rscc_init();
    if (!a630_a093_pdc_init()) return false;

    version = a630_a093_read(a630_a093_gmu, A630_A093_GMU_DTCM_VERSION);
    if (version <= A630_A093_GMU_OLD_FW_VERSION) {
        mask = 0xffffffffu;
        wanted = A630_A093_GMU_STARTED_OLD;
    } else {
        mask = A630_A093_GMU_STARTED_MASK;
        wanted = A630_A093_GMU_STARTED_NEW;
    }
    printf("a630: Alpha 0.9.3: Stage 14C, GMU version=%#x expects init=%#x mask=%#x chipid=%#x timeout=%ums\n",
        version, wanted, mask, chipid, timeout_ms);

    a630_a093_write(a630_a093_gmu, A630_A093_GMU_GENERAL_7, 1u); /* TCM retention */
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET, 1u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_FW_INIT_RESULT, 0u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_BOOT_CONFIG, 2u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_HFI_QTBL_ADDR, (uint32_t)A630_A093_GMU_HFI_IOVA);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_HFI_QTBL_INFO, 1u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_AHB_FENCE_RANGE0, A630_A093_GMU_AHB_FENCE_VALUE);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_CFG, 0x4052u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_PWR_COL_CP_RESP, 0u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_HFI_SFR_ADDR, chipid);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_PWR_COL_CP_MSG,
        (uint32_t)A630_A093_GMU_LOG_IOVA | (A630_A093_GMU_LOG_SIZE / PAGE_SIZE - 1u));
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_SYS_BUS_CONFIG, 1u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_ICACHE_CONFIG, 1u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_DCACHE_CONFIG, 1u);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_PWR_COL_INTER_FRAME, A630_A093_GMU_PWR_COL_VALUE);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_RPMH_CTRL,
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_RPMH_CTRL) | A630_A093_GMU_RPMH_CTRL_ALL);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_GMU2HOST_INTR_CLR, 0xffffffffu);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_INIT, 0u);
    a630_a093_barrier();
    if (a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET) != 1u ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_BOOT_CONFIG) != 2u ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_QTBL_ADDR) != (uint32_t)A630_A093_GMU_HFI_IOVA ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_QTBL_INFO) != 1u ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_INIT) != 0u ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_SFR_ADDR) != chipid ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_GENERAL_7) != 1u ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_PWR_COL_CP_MSG) !=
            ((uint32_t)A630_A093_GMU_LOG_IOVA | (A630_A093_GMU_LOG_SIZE / PAGE_SIZE - 1u))) {
        printf("a630: Alpha 0.9.3: GMU pre-start register readback failed; CM3 remains in reset\n");
        return false;
    }

    printf("a630: Alpha 0.9.3: releasing GMU CM3 reset; HFI_CTRL_INIT remains clear and GX stays off\n");
    started_at = mach_absolute_time();
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET, 0u);
    for (uint32_t i = 0; i < timeout_ms * 10u; i++) {
        result = a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_FW_INIT_RESULT);
        if ((result & mask) == wanted || result == A630_A093_GMU_FAILED_OLD ||
            ((version > A630_A093_GMU_OLD_FW_VERSION) && (result & 0x0e00u) != 0u)) {
            break;
        }
        delay_for_interval(100u, NSEC_PER_USEC);
    }
    absolutetime_to_nanoseconds(mach_absolute_time() - started_at, &elapsed_ns);
    if ((result & mask) != wanted) {
        a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET, 1u);
        a630_a093_barrier();
        printf("a630: Alpha 0.9.3: GMU startup FAILED, result=%#x elapsed=%lluus; CM3 returned to reset\n",
            result, (unsigned long long)(elapsed_ns / 1000u));
        return false;
    }
    a630_a093_gmu_running = true;
    printf("a630: Alpha 0.9.3: GMU firmware RUNNING, result=%#x elapsed=%lluus\n",
        result, (unsigned long long)(elapsed_ns / 1000u));
    printf("a630: Alpha 0.9.3: GMU HFI status=%#x version=%#x gmu2host=%#x AO interrupt=%#x\n",
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_STATUS),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_VERSION),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_GMU2HOST_INTR_INFO),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_AO_HOST_INTERRUPT));
    printf("a630: Alpha 0.9.3: GMU RPMh power=%#x SPTPRAC=%#x AHB fence=%#x, GX GDSCR=%#x\n",
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_RPMH_POWER_STATE),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_SPTPRAC_STATUS),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_AHB_FENCE_STATUS),
        a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR));
    {
        uint32_t fsr = a630_a093_read(a630_a093_smmu, cb1 + A630_A093_SMMU_CB_FSR);
        if ((fsr & ~0x600u) != 0u) {
            a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET, 1u);
            a630_a093_barrier();
            a630_a093_gmu_running = false;
            printf("a630: Alpha 0.9.3: CB1 SMMU fault after GMU startup, FSR=%#x; CM3 returned to reset\n", fsr);
            return false;
        }
    }
    if ((a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR) & A630_A093_POWER_ON) != 0u) {
        a630_a093_write(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET, 1u);
        a630_a093_barrier();
        a630_a093_gmu_running = false;
        printf("a630: Alpha 0.9.3: unexpected GX power-on during Stage 14; CM3 returned to reset\n");
        return false;
    }
    printf("a630: Alpha 0.9.3: Stage 14C complete; firmware initialized, HFI not started, GX remains OFF\n");
    return true;
}

static void
 a630_a093_stage14(void)
{
    uint32_t requested = 0;
    if (!a630_a099a_stage_requested(14u)) {
        return;
    }
    requested = a630_a099a_stage17_request;
    printf("a630: Enchilada Adreno 630 Alpha 0.9.3, requested stage=%u\n", requested);
    printf("a630: Alpha 0.9.3: Stage 14A GMU SMMU buffers; 14B embedded firmware; 14C GMU startup\n");
    if (!a630_a093_stage14a()) {
        printf("a630: Alpha 0.9.3: Stage 14A failed; later substages skipped\n");
        return;
    }
    if (!a630_a093_stage14b()) {
        printf("a630: Alpha 0.9.3: Stage 14B failed; GMU remains held in reset\n");
        return;
    }
    if (!a630_a093_stage14c()) {
        printf("a630: Alpha 0.9.3: Stage 14C failed; no HFI or GX work attempted\n");
        return;
    }
    printf("a630: Stage 14 complete; GMU firmware is running, HFI and GX remain unstarted\n");
}

#endif /* HAKIOS_A630_ALPHA093_INC */
