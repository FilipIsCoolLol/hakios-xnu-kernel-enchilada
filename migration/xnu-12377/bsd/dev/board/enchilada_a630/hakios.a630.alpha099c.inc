/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.9C, Stage 18C.
 *
 * Renders a 256-step HSV rainbow and a 256-step grayscale ramp with the
 * already-validated Stage 18B A630 2D blitter. The image is composed of
 * 256 four-pixel-wide vertical bars in each half of the 1080x2280 target.
 *
 * This stage reuses Stage 17's initialized GPU/CP/SMMU state and Stage 18B's
 * validated render-target allocation and mapping. It does not initialize
 * the GMU, reload firmware, change the Enchilada GMU chip ID, or create a
 * user-client GPU interface. Pixel readback is checked before presentation.
 */
#ifndef HAKIOS_A630_ALPHA099C_INC
#define HAKIOS_A630_ALPHA099C_INC

#define A630_A099C_BAR_COUNT               256u
#define A630_A099C_BAR_WIDTH               4u
#define A630_A099C_PALETTE_WIDTH           (A630_A099C_BAR_COUNT * A630_A099C_BAR_WIDTH)
#define A630_A099C_MARGIN_X                ((A630_A099B_TARGET_WIDTH - A630_A099C_PALETTE_WIDTH) / 2u)
#define A630_A099C_SECTION_HEIGHT          (A630_A099B_TARGET_HEIGHT / 2u)
#define A630_A099C_RAINBOW_SAMPLE_Y        (A630_A099C_SECTION_HEIGHT / 2u)
#define A630_A099C_GRAY_SAMPLE_Y           (A630_A099C_SECTION_HEIGHT + (A630_A099C_SECTION_HEIGHT / 2u))
#define A630_A099C_DRAW_CALLS              (1u + (A630_A099C_BAR_COUNT * 2u))
#define A630_A099C_WORDS_PER_DRAW          31u
#define A630_A099C_BLITS_PER_BATCH         96u
#define A630_A099C_BATCH_OVERHEAD_WORDS    15u /* marker, CCU register, two events and final wait */
#define A630_A099C_BATCH_WORD_BUDGET       ((A630_A099C_BLITS_PER_BATCH * A630_A099C_WORDS_PER_DRAW) + \
                                            A630_A099C_BATCH_OVERHEAD_WORDS)
#define A630_A099C_DEFAULT_HOLD_FRAMES     180u
#define A630_A099C_MAX_HOLD_FRAMES         180u

_Static_assert(A630_A099C_PALETTE_WIDTH <= A630_A099B_TARGET_WIDTH,
    "Stage 18C palette must fit inside the Enchilada target");
_Static_assert(A630_A099C_BATCH_WORD_BUDGET < (A630_A097_GPU_RING_WORDS / 2u),
    "Stage 18C PM4 batch must stay below half of the CP ring");

static bool a630_a099c_attempted;

/* 256 evenly spaced HSV hues, full saturation and value, no floating point. */
static void
 a630_a099c_hue_rgb(uint32_t hue, uint32_t *red, uint32_t *green, uint32_t *blue)
{
    uint32_t segment = (hue * 6u) / A630_A099C_BAR_COUNT;
    uint32_t fraction = (hue * 6u) % A630_A099C_BAR_COUNT;
    uint32_t down = 255u - fraction;

    switch (segment) {
    case 0u: *red = 255u; *green = fraction; *blue = 0u; break;
    case 1u: *red = down; *green = 255u; *blue = 0u; break;
    case 2u: *red = 0u; *green = 255u; *blue = fraction; break;
    case 3u: *red = 0u; *green = down; *blue = 255u; break;
    case 4u: *red = fraction; *green = 0u; *blue = 255u; break;
    default: *red = 255u; *green = 0u; *blue = down; break;
    }
}

/* Same proven Stage 18B PM4 state, with arbitrary inclusive rectangle bounds. */
static void
 a630_a099c_ring_fill_rect(uint32_t left, uint32_t top,
    uint32_t right, uint32_t bottom,
    uint32_t red, uint32_t green, uint32_t blue)
{
    a630_a099b_ring_register(A630_A099B_GRAS_2D_DST_TL,
        left | (top << 16));
    a630_a099b_ring_register(A630_A099B_GRAS_2D_DST_BR,
        right | (bottom << 16));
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
 a630_a099c_ring_preflight(void)
{
    uint32_t pending = (a630_a097_ring_write + A630_A097_GPU_RING_WORDS -
        a630_a097_ring_sent) % A630_A097_GPU_RING_WORDS;

    if (pending != 0u) {
        printf("a630: Alpha 0.9.9C: CP ring is not idle at batch start, pending=%u words\n", pending);
        return false;
    }
    if (A630_A099C_BATCH_WORD_BUDGET >= (A630_A097_GPU_RING_WORDS / 2u)) {
        printf("a630: Alpha 0.9.9C: per-batch PM4 budget exceeds the safe ring limit\n");
        return false;
    }
    printf("a630: Alpha 0.9.9C: PM4 preflight passed, draws=%u batches=%u max_batch_words=%u ring=%u words\n",
        A630_A099C_DRAW_CALLS,
        (A630_A099C_DRAW_CALLS + A630_A099C_BLITS_PER_BATCH - 1u) / A630_A099C_BLITS_PER_BATCH,
        A630_A099C_BATCH_WORD_BUDGET, A630_A097_GPU_RING_WORDS);
    return true;
}

static void
 a630_a099c_queue_one_draw(uint32_t draw_index)
{
    if (draw_index == 0u) {
        /* Clear the full target first, including the 28-pixel side margins. */
        a630_a099c_ring_fill_rect(0u, 0u,
            A630_A099B_TARGET_WIDTH - 1u, A630_A099B_TARGET_HEIGHT - 1u,
            0u, 0u, 0u);
    } else if (draw_index <= A630_A099C_BAR_COUNT) {
        uint32_t hue = draw_index - 1u;
        uint32_t red, green, blue;
        uint32_t left = A630_A099C_MARGIN_X + (hue * A630_A099C_BAR_WIDTH);
        uint32_t right = left + A630_A099C_BAR_WIDTH - 1u;

        a630_a099c_hue_rgb(hue, &red, &green, &blue);
        a630_a099c_ring_fill_rect(left, 0u, right,
            A630_A099C_SECTION_HEIGHT - 1u, red, green, blue);
    } else {
        uint32_t gray = draw_index - 1u - A630_A099C_BAR_COUNT;
        uint32_t left = A630_A099C_MARGIN_X + (gray * A630_A099C_BAR_WIDTH);
        uint32_t right = left + A630_A099C_BAR_WIDTH - 1u;

        a630_a099c_ring_fill_rect(left, A630_A099C_SECTION_HEIGHT, right,
            A630_A099B_TARGET_HEIGHT - 1u, gray, gray, gray);
    }
}

static bool
 a630_a099c_queue_gradient(void)
{
    for (uint32_t batch_start = 0u; batch_start < A630_A099C_DRAW_CALLS;
         batch_start += A630_A099C_BLITS_PER_BATCH) {
        uint32_t batch_count = A630_A099C_DRAW_CALLS - batch_start;
        if (batch_count > A630_A099C_BLITS_PER_BATCH) {
            batch_count = A630_A099C_BLITS_PER_BATCH;
        }

        if (batch_start == 0u) {
            a630_a097_ring_command(A630_A099B_CP_SET_MARKER, 1u);
            a630_a097_ring_word(12u);
            a630_a099b_ring_register(A630_A099B_RB_CCU_CNTL, 0x10000000u);
        }

        for (uint32_t i = 0u; i < batch_count; i++) {
            a630_a099c_queue_one_draw(batch_start + i);
        }

        if ((batch_start + batch_count) == A630_A099C_DRAW_CALLS) {
            /* Flush color and cache only after the final palette stripe. */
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
        }

        if (!a630_a097_ring_run("Stage 18C 256-color gradient batch")) {
            printf("a630: Alpha 0.9.9C: CP batch failed at draw=%u count=%u\n",
                batch_start, batch_count);
            return false;
        }
        printf("a630: Alpha 0.9.9C: completed blit batch %u..%u\n",
            batch_start, batch_start + batch_count - 1u);
    }
    return true;
}

static bool
 a630_a099c_verify_and_present(void)
{
    const volatile uint8_t *pixels;
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;
    uint32_t mismatches = 0u;
    uint32_t checked = 0u;
    uint32_t hold_frames = A630_A099C_DEFAULT_HOLD_FRAMES;
    uint32_t hold_us;

    a630_a094_cache_invalidate(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    if (scratch[8] != A630_A099B_COLOR_FLUSH_TAG ||
        scratch[4] != A630_A099B_CACHE_FLUSH_TAG) {
        printf("a630: Alpha 0.9.9C: GPU completion/cache event tags mismatch, color=%#x cache=%#x\n",
            scratch[8], scratch[4]);
        return false;
    }

    a630_a094_cache_invalidate(a630_a099b_target.va, a630_a099b_target.alloc_bytes);
    pixels = (const volatile uint8_t *)(uintptr_t)a630_a099b_target.va;

    for (uint32_t i = 0u; i < A630_A099C_BAR_COUNT; i++) {
        uint32_t red, green, blue;
        uint32_t x = A630_A099C_MARGIN_X + (i * A630_A099C_BAR_WIDTH) +
            (A630_A099C_BAR_WIDTH / 2u);
        uint32_t offset = (A630_A099C_RAINBOW_SAMPLE_Y * A630_A099B_TARGET_ROW_BYTES) +
            (x * 4u);

        a630_a099c_hue_rgb(i, &red, &green, &blue);
        checked++;
        if (pixels[offset + 0u] != blue || pixels[offset + 1u] != green ||
            pixels[offset + 2u] != red || pixels[offset + 3u] != 255u) {
            if (mismatches < 8u) {
                printf("a630: Alpha 0.9.9C: rainbow mismatch index=%u expected BGRA=%u,%u,%u,255\n",
                    i, blue, green, red);
                printf("a630: Alpha 0.9.9C: rainbow got=%u,%u,%u,%u\n",
                    pixels[offset + 0u], pixels[offset + 1u],
                    pixels[offset + 2u], pixels[offset + 3u]);
            }
            mismatches++;
        }
    }

    for (uint32_t i = 0u; i < A630_A099C_BAR_COUNT; i++) {
        uint32_t x = A630_A099C_MARGIN_X + (i * A630_A099C_BAR_WIDTH) +
            (A630_A099C_BAR_WIDTH / 2u);
        uint32_t offset = (A630_A099C_GRAY_SAMPLE_Y * A630_A099B_TARGET_ROW_BYTES) +
            (x * 4u);
        uint32_t gray = i;

        checked++;
        if (pixels[offset + 0u] != gray || pixels[offset + 1u] != gray ||
            pixels[offset + 2u] != gray || pixels[offset + 3u] != 255u) {
            if (mismatches < 8u) {
                printf("a630: Alpha 0.9.9C: grayscale mismatch index=%u expected BGRA=%u,%u,%u,255\n",
                    i, gray, gray, gray);
                printf("a630: Alpha 0.9.9C: grayscale got=%u,%u,%u,%u\n",
                    pixels[offset + 0u], pixels[offset + 1u],
                    pixels[offset + 2u], pixels[offset + 3u]);
            }
            mismatches++;
        }
    }

    if (pixels[0] != 0u || pixels[1] != 0u || pixels[2] != 0u || pixels[3] != 255u) {
        printf("a630: Alpha 0.9.9C: black side-margin sample failed\n");
        mismatches++;
    }
    if (mismatches != 0u || checked != 512u) {
        printf("a630: Alpha 0.9.9C: readback failed, checked=%u mismatches=%u; frame not presented\n",
            checked, mismatches);
        return false;
    }

    (void)PE_parse_boot_argn("adreno_18c_hold_frames", &hold_frames, sizeof(hold_frames));
    if (hold_frames > A630_A099C_MAX_HOLD_FRAMES) {
        printf("a630: Alpha 0.9.9C: adreno_18c_hold_frames=%u exceeds the safe limit; clamping to %u\n",
            hold_frames, A630_A099C_MAX_HOLD_FRAMES);
        hold_frames = A630_A099C_MAX_HOLD_FRAMES;
    }
    hold_us = (uint32_t)(((uint64_t)hold_frames * 1000000ull + 30u) / 60u);

    printf("a630: Alpha 0.9.9C: verified 256 rainbow samples and 256 grayscale samples, total=%u\n",
        checked);
    printf("a630: Alpha 0.9.9C: presenting verified GPU color-gradient frame; holding for %u refresh periods (~%u ms)\n",
        hold_frames, (hold_us + 500u) / 1000u);
    MiniIOMobileFramebufferShow((const uint8_t *)(uintptr_t)a630_a099b_target.va,
        A630_A099B_TARGET_WIDTH, A630_A099B_TARGET_HEIGHT, A630_A099B_TARGET_ROW_BYTES);
    if (hold_us != 0u) delay_for_interval(hold_us, NSEC_PER_USEC);
    return true;
}

static bool
 a630_a099c_stage18c(void)
{
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;

    if (a630_a099c_attempted) {
        printf("a630: Alpha 0.9.9C: Stage 18C is one-shot per boot; refusing a second attempt\n");
        return false;
    }
    a630_a099c_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.9.9C, Stage 18C 256-color test\n");
    printf("a630: rendering 256 HSV rainbow hues and 256 grayscale levels plus black background\n");
    printf("a630: splitting 513 total blits into 96-draw CP-ring batches\n");
    printf("a630: reusing the validated Stage 17 CP state and Stage 18B target mapping path\n");

    if (!a630_a097_complete || !a630_a097_power_ready ||
        !a630_a097_smmu_ready || !a630_a097_zap_authenticated ||
        !a630_a097_cp_ready) {
        printf("a630: Alpha 0.9.9C: Stage 17 completion invariants are not all set; no blitter commands submitted\n");
        return false;
    }
    if (!a630_a099b_console_preflight()) return false;
    if (!a630_a099b_map_target()) return false;
    if (!a630_a099c_ring_preflight()) return false;

    scratch[4] = 0u;
    scratch[8] = 0u;
    a630_a072_clean_to_memory(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    a630_a093_barrier();

    if (!a630_a099c_queue_gradient()) {
        printf("a630: Alpha 0.9.9C: gradient batch sequence did not complete; frame not presented\n");
        return false;
    }
    if (!a630_a099c_verify_and_present()) {
        printf("a630: Alpha 0.9.9C: GPU color-gradient readback/presentation verification failed\n");
        return false;
    }

    printf("a630: Alpha 0.9.9C: 256-color gradient verified; Stage 18C complete\n");
    return true;
}

#endif /* HAKIOS_A630_ALPHA099C_INC */
