/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.9B, Stage 18B.
 *
 * First real GPU-rendering experiment. It reuses the already-proven Alpha
 * 0.9.7 command processor, SQE, GMU, ZAP and SID0/CB0 context. The new pieces
 * are limited to an additional multi-L2 target mapping and the A630 2D-blit
 * PM4 sequence, informed by the OnePlus 6T SDM845/A630 implementation.
 *
 * The target is Enchilada's measured 1080 x 2280 display. The GPU renders to
 * a private SMMU-mapped buffer. After GPU readback verification,
 * MiniIOMobileFramebufferShow copies those pixels to XNU's existing CPU
 * framebuffer. This is not direct DPU/DSI scanout.
 *
 * This file must be included after Alpha 0.9.9A and Alpha 0.9.7.
 */
#ifndef HAKIOS_A630_ALPHA099B_INC
#define HAKIOS_A630_ALPHA099B_INC

#define A630_A099B_TARGET_WIDTH             1080u
#define A630_A099B_TARGET_HEIGHT            2280u
#define A630_A099B_TARGET_ROW_BYTES         4352u /* 1088 32-bit pixels, 64-byte aligned */
#define A630_A099B_TARGET_BYTES             (A630_A099B_TARGET_ROW_BYTES * A630_A099B_TARGET_HEIGHT)
#define A630_A099B_TARGET_MAPPED_BYTES      ((A630_A099B_TARGET_BYTES + A630_A097_GPU_SMMU_PAGE_MASK) & \
                                             ~A630_A097_GPU_SMMU_PAGE_MASK)
#define A630_A099B_TARGET_IOVA              0x02000000ull
#define A630_A099B_L2_SHIFT                 21u
#define A630_A099B_L2_SPAN                  (1u << A630_A099B_L2_SHIFT)
#define A630_A099B_L3_ENTRIES               512u
#define A630_A099B_MAX_L2_TABLES            5u
#define A630_A099B_TARGET_FIRST_L2          ((uint32_t)(A630_A099B_TARGET_IOVA >> A630_A099B_L2_SHIFT))
#define A630_A099B_TARGET_PAGE_COUNT        (A630_A099B_TARGET_MAPPED_BYTES / A630_A097_GPU_SMMU_PAGE_SIZE)
#define A630_A099B_MAP_TIMEOUT_US           10000u
#define A630_A099B_CACHE_LINE               64u

/* A6xx / Adreno 630 PM4 commands used by the 6T Stage 22 reference. */
#define A630_A099B_CP_BLIT                  0x2cu
#define A630_A099B_CP_EVENT_WRITE            0x46u
#define A630_A099B_CP_SET_MARKER             0x65u
#define A630_A099B_CP_WAIT_FOR_IDLE          0x26u

/* A630 2D blitter registers, in PM4 register-word units. */
#define A630_A099B_RB_CCU_CNTL               0x8e07u
#define A630_A099B_GRAS_2D_BLIT_CNTL         0x8400u
#define A630_A099B_GRAS_2D_DST_TL            0x8405u
#define A630_A099B_GRAS_2D_DST_BR            0x8406u
#define A630_A099B_RB_2D_BLIT_CNTL           0x8c00u
#define A630_A099B_RB_2D_PIXEL_CNTL          0x8c01u
#define A630_A099B_RB_2D_DST_INFO            0x8c17u
#define A630_A099B_RB_2D_DST                0x8c18u
#define A630_A099B_RB_2D_DST_PITCH           0x8c1au
#define A630_A099B_RB_2D_SRC_SOLID_C0        0x8c2cu
#define A630_A099B_SP_2D_DST_FORMAT          0xacc0u

#define A630_A099B_FORMAT_8888              0x30u
#define A630_A099B_BLIT_SOLID_8888           ((1u << 7) | (A630_A099B_FORMAT_8888 << 8) | \
                                             (0x0fu << 20) | (0x10u << 24))
#define A630_A099B_DST_BGRA_LINEAR           (A630_A099B_FORMAT_8888 | (1u << 10))
#define A630_A099B_EVENT_FLUSH_COLOR         0x1du
#define A630_A099B_EVENT_CACHE_FLUSH         0x04u
#define A630_A099B_COLOR_FLUSH_TAG           0x0c0c0c0cu
#define A630_A099B_CACHE_FLUSH_TAG           0x0d0e0d0eu
#define A630_A099B_DISPLAY_REFRESH_HZ        60u
#define A630_A099B_DEFAULT_HOLD_FRAMES       60u
#define A630_A099B_MAX_HOLD_FRAMES           180u

static struct a630_a097_gpu_buffer a630_a099b_target;
static uint64_t *a630_a099b_target_l3[A630_A099B_MAX_L2_TABLES];
static uint64_t a630_a099b_target_l3_pa[A630_A099B_MAX_L2_TABLES];
static bool a630_a099b_attempted;
static bool a630_a099b_target_mapped;

extern void MiniIOMobileFramebufferShow(const uint8_t *pixels, uint32_t width,
    uint32_t height, uint32_t row_bytes);

static bool
 a630_a099b_console_preflight(void)
{
    PE_Video video = { 0 };
    int status = PE_current_console(&video);
    uint64_t minimum_row = (uint64_t)A630_A099B_TARGET_WIDTH * 4u;

    if (status != 0 || video.v_baseAddr == 0u ||
        video.v_width != A630_A099B_TARGET_WIDTH ||
        video.v_height != A630_A099B_TARGET_HEIGHT || video.v_depth != 32u ||
        video.v_rowBytes < minimum_row) {
        printf("a630: Alpha 0.9.9B: refusing frame presentation, PE_Video status=%d base=%#lx "
            "width=%lu height=%lu rowbytes=%lu depth=%lu; expected 1080x2280x32\n",
            status, (unsigned long)video.v_baseAddr, (unsigned long)video.v_width,
            (unsigned long)video.v_height, (unsigned long)video.v_rowBytes,
            (unsigned long)video.v_depth);
        return false;
    }

    printf("a630: Alpha 0.9.9B: console preflight passed, PE_Video base=%#lx "
        "1080x2280 rowbytes=%lu depth=32; GPU target stride=%u\n",
        (unsigned long)video.v_baseAddr, (unsigned long)video.v_rowBytes,
        A630_A099B_TARGET_ROW_BYTES);
    return true;
}

/*
 * Add a 9.5 MiB target across five new L2 entries. Alpha 0.9.7's existing
 * ring/SQE L3 table (L2[8]) and scratch table (L2[9]) remain untouched.
 * The table entries are published only after every target PTE is validated.
 */
static bool
 a630_a099b_map_target(void)
{
    uint64_t *l2;
    uint32_t page_count, l2_count, first_l2;
    uint32_t cb0 = A630_A093_SMMU_CB_BASE;
    uint64_t first_pa, middle_pa, last_pa;
    uint32_t tlb_status = 1u;

    if (a630_a099b_target_mapped) return true;
    if (!a630_a072_smmu_active || !a630_a097_smmu_ready ||
        a630_a072_l2_va == 0u || a630_a072_root_va == 0u ||
        a630_a072_scratch_va == 0u || a630_a093_smmu == 0u ||
        a630_a07_smmu_base == 0u) {
        printf("a630: Alpha 0.9.9B: existing Enchilada SID0/CB0 translation is not ready\n");
        return false;
    }

    if (!a630_a097_alloc_buffer(&a630_a099b_target,
            A630_A099B_TARGET_IOVA, A630_A099B_TARGET_BYTES)) {
        printf("a630: Alpha 0.9.9B: GPU render target allocation failed\n");
        return false;
    }
    if (a630_a099b_target.mapped_bytes != A630_A099B_TARGET_MAPPED_BYTES ||
        a630_a099b_target.alloc_bytes < a630_a099b_target.mapped_bytes ||
        a630_a099b_target.va == 0u ||
        (a630_a099b_target.va & A630_A097_GPU_SMMU_PAGE_MASK) != 0u ||
        (A630_A099B_TARGET_IOVA & (A630_A099B_L2_SPAN - 1u)) != 0u) {
        printf("a630: Alpha 0.9.9B: render target geometry/allocation invariant failed\n");
        return false;
    }

    page_count = a630_a099b_target.mapped_bytes / A630_A097_GPU_SMMU_PAGE_SIZE;
    first_l2 = (uint32_t)(a630_a099b_target.iova >> A630_A099B_L2_SHIFT);
    l2_count = (page_count + A630_A099B_L3_ENTRIES - 1u) / A630_A099B_L3_ENTRIES;
    if (page_count != A630_A099B_TARGET_PAGE_COUNT || first_l2 != A630_A099B_TARGET_FIRST_L2 ||
        l2_count == 0u || l2_count > A630_A099B_MAX_L2_TABLES ||
        first_l2 + l2_count > 512u) {
        printf("a630: Alpha 0.9.9B: target requires unsupported SMMU geometry, pages=%u L2=%u+%u\n",
            page_count, first_l2, l2_count);
        return false;
    }

    l2 = (uint64_t *)(uintptr_t)a630_a072_l2_va;
    for (uint32_t i = 0u; i < l2_count; i++) {
        if (l2[first_l2 + i] != 0u) {
            printf("a630: Alpha 0.9.9B: refusing occupied CB0 L2 slot %u, descriptor=%#llx\n",
                first_l2 + i, (unsigned long long)l2[first_l2 + i]);
            return false;
        }
    }

    for (uint32_t i = 0u; i < l2_count; i++) {
        uint64_t table_pa = 0u;
        uint64_t *table = a630_a072_new_table(&table_pa);
        if (table == NULL || table_pa == 0u ||
            (table_pa & (A630_A072_PAGE_SIZE - 1u)) != 0u ||
            table_pa >= A630_A097_GPU_PHYS_LIMIT ||
            kvtophys((vm_offset_t)table) != table_pa) {
            printf("a630: Alpha 0.9.9B: failed to allocate valid target L3 table %u\n", i);
            return false;
        }
        a630_a099b_target_l3[i] = table;
        a630_a099b_target_l3_pa[i] = table_pa;
    }

    for (uint32_t page = 0u; page < page_count; page++) {
        uint32_t table_index = page / A630_A099B_L3_ENTRIES;
        uint32_t table_slot = page % A630_A099B_L3_ENTRIES;
        vm_offset_t page_va = a630_a099b_target.va +
            (vm_offset_t)page * A630_A097_GPU_SMMU_PAGE_SIZE;
        uint64_t page_pa = kvtophys(page_va);
        uint64_t descriptor;

        if (table_index >= l2_count || page_pa == 0u ||
            (page_pa & A630_A097_GPU_SMMU_PAGE_MASK) != 0u ||
            page_pa >= A630_A097_GPU_PHYS_LIMIT ||
            a630_a099b_target_l3[table_index][table_slot] != 0u) {
            printf("a630: Alpha 0.9.9B: refusing invalid target page %u, PA=%#llx table=%u slot=%u\n",
                page, (unsigned long long)page_pa, table_index, table_slot);
            return false;
        }
        descriptor = (page_pa & A630_A097_GPU_PTE_ADDR_MASK) | A630_A097_GPU_PTE_ATTR;
        a630_a099b_target_l3[table_index][table_slot] = descriptor;
    }

    for (uint32_t i = 0u; i < l2_count; i++) {
        a630_a072_clean_to_memory((vm_offset_t)a630_a099b_target_l3[i], A630_A072_PAGE_SIZE);
    }
    a630_a093_barrier();
    for (uint32_t i = 0u; i < l2_count; i++) {
        l2[first_l2 + i] = a630_a099b_target_l3_pa[i] | A630_A097_GPU_PTE_TABLE;
    }
    a630_a072_clean_to_memory(a630_a072_l2_va, A630_A072_PAGE_SIZE);
    a630_a072_smmu_write(cb0 + A630_A072_SMMU_CB_TLBIASID, 0u);
    a630_a072_smmu_write(cb0 + A630_A072_SMMU_CB_TLBSYNC, 1u);

    for (uint32_t elapsed = 0u; elapsed < A630_A099B_MAP_TIMEOUT_US; elapsed += 10u) {
        tlb_status = a630_a072_cb_read(cb0, A630_A07_SMMU_CB_TLBSTATUS);
        if ((tlb_status & 1u) == 0u) break;
        delay_for_interval(10u, NSEC_PER_USEC);
    }
    if ((tlb_status & 1u) != 0u) {
        printf("a630: Alpha 0.9.9B: CB0 TLB sync timed out, TLBSTATUS=%#x\n", tlb_status);
        return false;
    }

    first_pa = kvtophys(a630_a099b_target.va);
    middle_pa = kvtophys(a630_a099b_target.va +
        (vm_offset_t)(page_count / 2u) * A630_A097_GPU_SMMU_PAGE_SIZE);
    last_pa = kvtophys(a630_a099b_target.va +
        (vm_offset_t)(page_count - 1u) * A630_A097_GPU_SMMU_PAGE_SIZE);
    if (!a630_a097_cb0_atos(A630_A099B_TARGET_IOVA, first_pa, "18B target first page") ||
        !a630_a097_cb0_atos(A630_A099B_TARGET_IOVA +
            (uint64_t)(page_count / 2u) * A630_A097_GPU_SMMU_PAGE_SIZE,
            middle_pa, "18B target middle page") ||
        !a630_a097_cb0_atos(A630_A099B_TARGET_IOVA +
            (uint64_t)(page_count - 1u) * A630_A097_GPU_SMMU_PAGE_SIZE,
            last_pa, "18B target last page")) {
        printf("a630: Alpha 0.9.9B: render target SMMU ATOS verification failed\n");
        return false;
    }

    if ((a630_a093_read(a630_a093_smmu, cb0 + A630_A093_SMMU_CB_FSR) & ~0x600u) != 0u ||
        a630_a07_smmu_read(A630_A07_SMMU_SGFSR) != 0u) {
        printf("a630: Alpha 0.9.9B: SMMU reported a fault after installing target pages\n");
        return false;
    }

    a630_a099b_target_mapped = true;
    printf("a630: Alpha 0.9.9B: Stage 18B target mapping ready, IOVA=%#llx bytes=%u mapped=%u pages=%u L2 tables=%u\n",
        (unsigned long long)A630_A099B_TARGET_IOVA, A630_A099B_TARGET_BYTES,
        a630_a099b_target.mapped_bytes, page_count, l2_count);
    return true;
}

/* PM4 type-4 register write, with the same packet parity fields as Stage 17. */
static void
 a630_a099b_ring_register(uint32_t register_word, uint32_t value)
{
    uint32_t header = (4u << 28) | 1u |
        (a630_a097_odd_parity(1u) << 7) |
        (register_word << 8) |
        (a630_a097_odd_parity(register_word) << 27);
    a630_a097_ring_word(header);
    a630_a097_ring_word(value);
}

/* Draw one full-width band. Pixel memory order is BGRA, with 64-byte pitch alignment. */
static void
 a630_a099b_ring_fill(uint32_t top, uint32_t bottom,
    uint32_t red, uint32_t green, uint32_t blue)
{
    a630_a099b_ring_register(A630_A099B_GRAS_2D_DST_TL, top << 16);
    a630_a099b_ring_register(A630_A099B_GRAS_2D_DST_BR,
        (A630_A099B_TARGET_WIDTH - 1u) | ((bottom - 1u) << 16));
    a630_a099b_ring_register(A630_A099B_RB_2D_SRC_SOLID_C0 + 0u, red);
    a630_a099b_ring_register(A630_A099B_RB_2D_SRC_SOLID_C0 + 1u, green);
    a630_a099b_ring_register(A630_A099B_RB_2D_SRC_SOLID_C0 + 2u, blue);
    a630_a099b_ring_register(A630_A099B_RB_2D_SRC_SOLID_C0 + 3u, 255u);
    a630_a099b_ring_register(A630_A099B_RB_2D_BLIT_CNTL, A630_A099B_BLIT_SOLID_8888);
    a630_a099b_ring_register(A630_A099B_GRAS_2D_BLIT_CNTL, A630_A099B_BLIT_SOLID_8888);
    a630_a099b_ring_register(A630_A099B_SP_2D_DST_FORMAT,
        1u | (A630_A099B_FORMAT_8888 << 3) | (0x0fu << 12));
    a630_a099b_ring_register(A630_A099B_RB_2D_PIXEL_CNTL, 0u);
    a630_a099b_ring_register(A630_A099B_RB_2D_DST_INFO, A630_A099B_DST_BGRA_LINEAR);
    a630_a099b_ring_register(A630_A099B_RB_2D_DST, (uint32_t)A630_A099B_TARGET_IOVA);
    a630_a099b_ring_register(A630_A099B_RB_2D_DST + 1u, 0u);
    a630_a099b_ring_register(A630_A099B_RB_2D_DST_PITCH,
        A630_A099B_TARGET_ROW_BYTES >> 6);

    a630_a097_ring_command(A630_A099B_CP_WAIT_FOR_IDLE, 0u);
    a630_a097_ring_command(A630_A099B_CP_BLIT, 1u);
    a630_a097_ring_word(3u);
}

static bool
 a630_a099b_verify_and_present(void)
{
    const volatile uint8_t *pixels;
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;
    uint32_t middle_offset = (A630_A099B_TARGET_HEIGHT / 2u) * A630_A099B_TARGET_ROW_BYTES +
        (A630_A099B_TARGET_WIDTH / 2u) * 4u;
    uint32_t last_offset = (A630_A099B_TARGET_HEIGHT - 1u) * A630_A099B_TARGET_ROW_BYTES +
        (A630_A099B_TARGET_WIDTH - 1u) * 4u;
    uint32_t hold_frames = A630_A099B_DEFAULT_HOLD_FRAMES;
    uint32_t hold_us;

    a630_a094_cache_invalidate(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    if (scratch[8] != A630_A099B_COLOR_FLUSH_TAG ||
        scratch[4] != A630_A099B_CACHE_FLUSH_TAG) {
        printf("a630: Alpha 0.9.9B: GPU completion/cache event tags mismatch, color=%#x cache=%#x\n",
            scratch[8], scratch[4]);
        return false;
    }

    a630_a094_cache_invalidate(a630_a099b_target.va, a630_a099b_target.alloc_bytes);
    pixels = (const volatile uint8_t *)(uintptr_t)a630_a099b_target.va;
    /* split: more than 8 variadic arguments to printf crash this kernel's varargs path */
    printf("a630: Alpha 0.9.9B: BGRA readback first=%02x %02x %02x %02x\n",
        pixels[0], pixels[1], pixels[2], pixels[3]);
    printf("a630: Alpha 0.9.9B: BGRA readback middle=%02x %02x %02x %02x\n",
        pixels[middle_offset + 0u], pixels[middle_offset + 1u],
        pixels[middle_offset + 2u], pixels[middle_offset + 3u]);
    printf("a630: Alpha 0.9.9B: BGRA readback last=%02x %02x %02x %02x\n",
        pixels[last_offset + 0u], pixels[last_offset + 1u],
        pixels[last_offset + 2u], pixels[last_offset + 3u]);

    if (pixels[0] != 0u || pixels[1] != 128u || pixels[2] != 255u || pixels[3] != 255u ||
        pixels[middle_offset + 0u] != 255u || pixels[middle_offset + 1u] != 255u ||
        pixels[middle_offset + 2u] != 255u || pixels[middle_offset + 3u] != 255u ||
        pixels[last_offset + 0u] != 255u || pixels[last_offset + 1u] != 128u ||
        pixels[last_offset + 2u] != 0u || pixels[last_offset + 3u] != 255u) {
        printf("a630: Alpha 0.9.9B: pixel readback did not match the orange/white/blue target; refusing presentation\n");
        return false;
    }

    (void)PE_parse_boot_argn("adreno_18b_hold_frames", &hold_frames, sizeof(hold_frames));
    if (hold_frames > A630_A099B_MAX_HOLD_FRAMES) {
        printf("a630: Alpha 0.9.9B: adreno_18b_hold_frames=%u exceeds the safe limit; clamping to %u\n",
            hold_frames, A630_A099B_MAX_HOLD_FRAMES);
        hold_frames = A630_A099B_MAX_HOLD_FRAMES;
    }
    hold_us = (uint32_t)(((uint64_t)hold_frames * 1000000ull +
        (A630_A099B_DISPLAY_REFRESH_HZ / 2u)) / A630_A099B_DISPLAY_REFRESH_HZ);

    printf("a630: Alpha 0.9.9B: GPU pixel readback verified at first, center and final pixels\n");
    printf("a630: Alpha 0.9.9B: presenting one GPU-rendered frame; holding for %u display refreshes (~%u ms at %u Hz)\n",
        hold_frames, (hold_us + 500u) / 1000u, A630_A099B_DISPLAY_REFRESH_HZ);
    MiniIOMobileFramebufferShow((const uint8_t *)(uintptr_t)a630_a099b_target.va,
        A630_A099B_TARGET_WIDTH, A630_A099B_TARGET_HEIGHT, A630_A099B_TARGET_ROW_BYTES);
    if (hold_us != 0u) {
        /* The framebuffer keeps scanning this still image; do not re-submit 60 identical GPU blits. */
        delay_for_interval(hold_us, NSEC_PER_USEC);
    }
    return true;
}

static bool
 a630_a099b_stage18b(void)
{
    if (a630_a099b_attempted) {
        printf("a630: Alpha 0.9.9B: Stage 18B is one-shot per boot; refusing a second attempt\n");
        return false;
    }
    a630_a099b_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.9.9B, Stage 18B GPU rendering\n");
    printf("a630: reusing the validated Stage 17 GMU/HFI, ZAP, SQE, CP and SID0/CB0 state\n");
    printf("a630: rendering one 1080x2280 orange/white/blue frame with the A630 2D blitter\n");
    printf("a630: the displayed frame defaults to a 60-refresh hold; use adreno_18b_hold_frames=N to adjust it\n");

    if (!a630_a097_complete || !a630_a097_power_ready ||
        !a630_a097_smmu_ready || !a630_a097_zap_authenticated ||
        !a630_a097_cp_ready) {
        printf("a630: Alpha 0.9.9B: Stage 17 completion invariants are not all set; no blitter commands submitted\n");
        return false;
    }
    if (!a630_a099b_console_preflight()) return false;
    if (!a630_a099b_map_target()) return false;

    /* The 6T's A630 CCU configuration: two CCUs, bypass offset 0x20000. */
    a630_a097_ring_command(A630_A099B_CP_SET_MARKER, 1u);
    a630_a097_ring_word(12u); /* 2D blits follow */
    a630_a099b_ring_register(A630_A099B_RB_CCU_CNTL, 0x10000000u);

    a630_a099b_ring_fill(0u, 760u, 255u, 128u, 0u);       /* orange */
    a630_a099b_ring_fill(760u, 1520u, 255u, 255u, 255u);  /* white */
    a630_a099b_ring_fill(1520u, A630_A099B_TARGET_HEIGHT, 0u, 128u, 255u); /* blue */

    /* Flush color and cache, then have the CP write completion tags to scratch. */
    a630_a097_ring_command(A630_A099B_CP_EVENT_WRITE, 4u);
    a630_a097_ring_word(A630_A099B_EVENT_FLUSH_COLOR);
    a630_a097_ring_word((uint32_t)(A630_A097_GPU_SCRATCH_IOVA + 32u));
    a630_a097_ring_word(0u);
    a630_a097_ring_word(A630_A099B_COLOR_FLUSH_TAG);

    a630_a097_ring_command(A630_A099B_CP_EVENT_WRITE, 4u);
    a630_a097_ring_word(A630_A099B_EVENT_CACHE_FLUSH);
    a630_a097_ring_word((uint32_t)(A630_A097_GPU_SCRATCH_IOVA + 16u));
    a630_a097_ring_word(0u);
    a630_a097_ring_word(A630_A099B_CACHE_FLUSH_TAG);
    a630_a097_ring_command(A630_A099B_CP_WAIT_FOR_IDLE, 0u);

    if (!a630_a097_ring_run("Stage 18B A630 2D blit and cache flush")) {
        printf("a630: Alpha 0.9.9B: Stage 18B command submission failed; frame not presented\n");
        return false;
    }
    if (!a630_a099b_verify_and_present()) {
        printf("a630: Alpha 0.9.9B: GPU readback/presentation verification failed\n");
        return false;
    }

    printf("a630: Alpha 0.9.9B: GPU 2D rendering verified; Stage 18B complete\n");
    return true;
}

#endif /* HAKIOS_A630_ALPHA099B_INC */
