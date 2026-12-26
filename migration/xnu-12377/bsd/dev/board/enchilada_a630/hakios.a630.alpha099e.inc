/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.9E, Stage 18E.
 *
 * Animates the exact Stage 18D red apple on the native 1080x2280 target.
 * Each frame erases the prior apple's bounding rectangle (or clears the full
 * target on frame zero), redraws the unchanged 1,016-span silhouette at its
 * new position, flushes, waits for CP completion, checks GPU-written pixels,
 * and presents through the existing MiniIOMobileFramebuffer handoff.
 *
 * Only the already verified solid-color A630 2D blitter and the Stage 18D
 * span table are used. No new GPU packet types, 3D pipeline,
 * or scanout programming are introduced.
 */
#ifndef HAKIOS_A630_ALPHA099E_INC
#define HAKIOS_A630_ALPHA099E_INC

extern void loader_log_putc(char c);

#define A630_A099E_FRAME_COUNT              32u
#define A630_A099E_FRAME_DELAY_US           40000u  /* minimum pause between frames, nominally 25 fps */
#define A630_A099E_VELOCITY_X               18
#define A630_A099E_VELOCITY_Y               96
#define A630_A099E_DRAW_CALLS               (1u + A630_A099D_SPAN_COUNT)
#define A630_A099E_BLITS_PER_BATCH          A630_A099D_BLITS_PER_BATCH
#define A630_A099E_WORDS_PER_DRAW           A630_A099D_WORDS_PER_DRAW
#define A630_A099E_BATCH_OVERHEAD_WORDS     A630_A099D_BATCH_OVERHEAD_WORDS
#define A630_A099E_BATCH_WORD_BUDGET        ((A630_A099E_BLITS_PER_BATCH * A630_A099E_WORDS_PER_DRAW) + \
                                             A630_A099E_BATCH_OVERHEAD_WORDS)
#define A630_A099E_MAX_ORIGIN_X             (A630_A099B_TARGET_WIDTH - A630_A099D_ICON_WIDTH)
#define A630_A099E_MAX_ORIGIN_Y             (A630_A099B_TARGET_HEIGHT - A630_A099D_ICON_HEIGHT)
#define A630_A099E_VERIFY_SPAN_INDEX        (A630_A099D_SPAN_COUNT / 2u)

_Static_assert(A630_A099E_DRAW_CALLS == 1017u,
    "Stage 18E must redraw one clear plus the original 1,016 apple spans");
_Static_assert(A630_A099E_MAX_ORIGIN_X == 216u,
    "Stage 18E horizontal bounce range must fit the Enchilada panel");
_Static_assert(A630_A099E_MAX_ORIGIN_Y == 1344u,
    "Stage 18E vertical bounce range must fit the Enchilada panel");
_Static_assert(A630_A099E_BATCH_WORD_BUDGET < (A630_A097_GPU_RING_WORDS / 2u),
    "Stage 18E PM4 batch must stay below half of the CP ring");

static bool a630_a099e_attempted;

/* Record frame progress in XNULOADER's capture log without drawing console
 * text over the framebuffer while the apple is moving. */
static void
 a630_a099e_log_frame(uint32_t frame, uint32_t origin_x, uint32_t origin_y)
{
    char line[160];

    snprintf(line, sizeof(line),
        "a630: Alpha 0.9.9E: presented frame %u/%u at (%u,%u), pixel/erase checks passed\n",
        frame + 1u, A630_A099E_FRAME_COUNT, origin_x, origin_y);
    for (const char *p = line; *p != '\0'; p++) {
        loader_log_putc(*p);
    }
}

/* Reflect at an edge while preserving any overshoot, so no frame gets stuck. */
static void
 a630_a099e_advance_axis(int32_t *position, int32_t *velocity, int32_t maximum)
{
    int32_t next = *position + *velocity;

    if (next < 0) {
        next = -next;
        *velocity = -*velocity;
    } else if (next > maximum) {
        next = maximum - (next - maximum);
        *velocity = -*velocity;
    }
    *position = next;
}

/* Same cache/ring submission protocol as Stage 17, with success logging
 * suppressed so animation does not flood the visible boot console. */
static bool
 a630_a099e_ring_run(uint32_t frame, uint32_t batch)
{
    uint32_t taken = ~0u, status = ~0u, fault = ~0u;
    uint32_t end = a630_a097_ring_write;

    if (a630_a097_ring_write >= a630_a097_ring_sent) {
        a630_a093_cache_clean(a630_a097_ring.va + 4u * a630_a097_ring_sent,
            4u * (a630_a097_ring_write - a630_a097_ring_sent));
    } else {
        a630_a093_cache_clean(a630_a097_ring.va + 4u * a630_a097_ring_sent,
            4u * (A630_A097_GPU_RING_WORDS - a630_a097_ring_sent));
        a630_a093_cache_clean(a630_a097_ring.va, 4u * a630_a097_ring_write);
    }
    a630_a097_ring_sent = end;
    a630_a093_barrier();
    a630_a097_gpu_wr(A630_A097_CP_RB_WPTR, end);

    for (uint32_t elapsed = 0u; elapsed < A630_A097_CP_IDLE_TIMEOUT_US; elapsed += 100u) {
        taken = a630_a097_gpu_rd(A630_A097_CP_RB_RPTR);
        status = a630_a097_gpu_rd(A630_A097_CP_RBBM_STATUS);
        fault = a630_a097_gpu_rd(A630_A097_CP_HW_FAULT);
        if (taken == end && (status & ~1u) == 0u && fault == 0u) break;
        delay_for_interval(100u, NSEC_PER_USEC);
    }
    if (taken != end || (status & ~1u) != 0u || fault != 0u) {
        printf("a630: Alpha 0.9.9E: CP failed frame=%u batch=%u RPTR=%u expected=%u\n",
            frame, batch, taken, end);
        printf("a630: Alpha 0.9.9E: CP RBBM=%#x fault=%#x irq=%#x protect=%#x\n",
            status, fault,
            a630_a097_gpu_rd(A630_A097_CP_INTERRUPT_STATUS),
            a630_a097_gpu_rd(A630_A097_CP_PROTECT_STATUS));
        return false;
    }
    if ((a630_a093_read(a630_a093_smmu,
            A630_A093_SMMU_CB_BASE + A630_A093_SMMU_CB_FSR) & ~0x600u) != 0u ||
        a630_a07_smmu_read(A630_A07_SMMU_SGFSR) != 0u) {
        printf("a630: Alpha 0.9.9E: SMMU fault after frame=%u batch=%u\n", frame, batch);
        return false;
    }
    return true;
}

static bool
 a630_a099e_ring_preflight(void)
{
    uint32_t pending = (a630_a097_ring_write + A630_A097_GPU_RING_WORDS -
        a630_a097_ring_sent) % A630_A097_GPU_RING_WORDS;

    if (pending != 0u || A630_A099E_BATCH_WORD_BUDGET >= (A630_A097_GPU_RING_WORDS / 2u)) {
        printf("a630: Alpha 0.9.9E: CP ring preflight failed, pending=%u batch_words=%u\n",
            pending, A630_A099E_BATCH_WORD_BUDGET);
        return false;
    }
    printf("a630: Alpha 0.9.9E: animation preflight passed, frames=%u draws/frame=%u batches/frame=%u max_batch_words=%u\n",
        A630_A099E_FRAME_COUNT, A630_A099E_DRAW_CALLS,
        (A630_A099E_DRAW_CALLS + A630_A099E_BLITS_PER_BATCH - 1u) / A630_A099E_BLITS_PER_BATCH,
        A630_A099E_BATCH_WORD_BUDGET);
    return true;
}

static void
 a630_a099e_queue_one_draw(uint32_t draw_index, bool first_frame,
     uint32_t origin_x, uint32_t origin_y, uint32_t previous_x, uint32_t previous_y)
{
    if (draw_index == 0u) {
        if (first_frame) {
            a630_a099c_ring_fill_rect(0u, 0u,
                A630_A099B_TARGET_WIDTH - 1u, A630_A099B_TARGET_HEIGHT - 1u,
                0u, 0u, 0u);
        } else {
            /* Erase the entire previous icon canvas before drawing its new position. */
            a630_a099c_ring_fill_rect(previous_x, previous_y,
                previous_x + A630_A099D_ICON_WIDTH - 1u,
                previous_y + A630_A099D_ICON_HEIGHT - 1u,
                0u, 0u, 0u);
        }
    } else {
        const struct a630_a099d_span *span = &a630_a099d_spans[draw_index - 1u];
        uint32_t x0 = origin_x + (uint32_t)span->left;
        uint32_t x1 = origin_x + (uint32_t)span->right;
        uint32_t y = origin_y + (uint32_t)span->y;

        a630_a099c_ring_fill_rect(x0, y, x1, y, 255u, 0u, 0u);
    }
}

static bool
 a630_a099e_queue_frame(uint32_t frame, uint32_t origin_x, uint32_t origin_y,
     uint32_t previous_x, uint32_t previous_y)
{
    const bool first_frame = (frame == 0u);
    const uint32_t batches = (A630_A099E_DRAW_CALLS + A630_A099E_BLITS_PER_BATCH - 1u) /
        A630_A099E_BLITS_PER_BATCH;

    for (uint32_t batch_start = 0u, batch = 0u;
         batch_start < A630_A099E_DRAW_CALLS;
         batch_start += A630_A099E_BLITS_PER_BATCH, batch++) {
        uint32_t batch_count = A630_A099E_DRAW_CALLS - batch_start;
        if (batch_count > A630_A099E_BLITS_PER_BATCH) batch_count = A630_A099E_BLITS_PER_BATCH;

        if (first_frame && batch_start == 0u) {
            a630_a097_ring_command(A630_A099B_CP_SET_MARKER, 1u);
            a630_a097_ring_word(14u);
            a630_a099b_ring_register(A630_A099B_RB_CCU_CNTL, 0x10000000u);
        }

        for (uint32_t i = 0u; i < batch_count; i++) {
            a630_a099e_queue_one_draw(batch_start + i, first_frame,
                origin_x, origin_y, previous_x, previous_y);
        }

        if ((batch + 1u) == batches) {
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

        if (!a630_a099e_ring_run(frame, batch)) return false;
    }
    return true;
}

static bool
 a630_a099e_verify_frame(uint32_t frame, uint32_t origin_x, uint32_t origin_y,
     uint32_t previous_x, uint32_t previous_y, bool has_previous, bool moving_up)
{
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;
    const volatile uint8_t *pixels;
    const uint32_t verify_indices[3] = {
        0u, A630_A099E_VERIFY_SPAN_INDEX, A630_A099D_SPAN_COUNT - 1u
    };
    uint32_t checked = 0u;

    a630_a094_cache_invalidate(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    if (scratch[8] != A630_A099B_COLOR_FLUSH_TAG ||
        scratch[4] != A630_A099B_CACHE_FLUSH_TAG) {
        printf("a630: Alpha 0.9.9E: frame=%u GPU event tags mismatch color=%#x cache=%#x\n",
            frame, scratch[8], scratch[4]);
        return false;
    }

    a630_a094_cache_invalidate(a630_a099b_target.va, a630_a099b_target.alloc_bytes);
    pixels = (const volatile uint8_t *)(uintptr_t)a630_a099b_target.va;

    /* Validate the original silhouette near its top, middle and bottom. */
    for (uint32_t row = 0u; row < 3u; row++) {
        const struct a630_a099d_span *span = &a630_a099d_spans[verify_indices[row]];
        const uint32_t sample_x[3] = {
            origin_x + (uint32_t)span->left,
            origin_x + ((uint32_t)span->left + (uint32_t)span->right) / 2u,
            origin_x + (uint32_t)span->right
        };
        uint32_t sample_y = origin_y + (uint32_t)span->y;

        for (uint32_t sample = 0u; sample < 3u; sample++) {
            uint64_t offset = (uint64_t)sample_y * (uint64_t)A630_A099B_TARGET_ROW_BYTES +
                (uint64_t)sample_x[sample] * 4u;
            checked++;
            if (pixels[offset + 0u] != A630_A099D_EXPECTED_RED_B ||
                pixels[offset + 1u] != A630_A099D_EXPECTED_RED_G ||
                pixels[offset + 2u] != A630_A099D_EXPECTED_RED_R ||
                pixels[offset + 3u] != A630_A099D_EXPECTED_ALPHA) {
                printf("a630: Alpha 0.9.9E: red sample mismatch frame=%u row=%u sample=%u x=%u y=%u\n",
                    frame, row, sample, sample_x[sample], sample_y);
                printf("a630: Alpha 0.9.9E: red sample got BGRA=%u,%u,%u,%u\n",
                    pixels[offset], pixels[offset + 1u], pixels[offset + 2u],
                    pixels[offset + 3u]);
                return false;
            }
        }
    }

    if (has_previous) {
        /* The just-erased top edge is outside a downward-moving apple. After
         * the vertical bounce, use the just-erased bottom edge instead. */
        const struct a630_a099d_span *old_edge = moving_up ?
            &a630_a099d_spans[A630_A099D_SPAN_COUNT - 1u] : &a630_a099d_spans[0];
        uint32_t old_x = previous_x + ((uint32_t)old_edge->left + (uint32_t)old_edge->right) / 2u;
        uint32_t old_y = previous_y + (uint32_t)old_edge->y;
        uint64_t old_offset = (uint64_t)old_y * (uint64_t)A630_A099B_TARGET_ROW_BYTES +
            (uint64_t)old_x * 4u;
        checked++;
        if (pixels[old_offset + 0u] != 0u || pixels[old_offset + 1u] != 0u ||
            pixels[old_offset + 2u] != 0u || pixels[old_offset + 3u] != 255u) {
            printf("a630: Alpha 0.9.9E: previous-frame erase mismatch frame=%u x=%u y=%u BGRA=%u,%u,%u,%u\n",
                frame, old_x, old_y, pixels[old_offset], pixels[old_offset + 1u],
                pixels[old_offset + 2u], pixels[old_offset + 3u]);
            return false;
        }
    }

    /* The apple never reaches the four physical target corners. */
    {
        const uint32_t corner_x[4] = { 0u, A630_A099B_TARGET_WIDTH - 1u,
            0u, A630_A099B_TARGET_WIDTH - 1u };
        const uint32_t corner_y[4] = { 0u, 0u,
            A630_A099B_TARGET_HEIGHT - 1u, A630_A099B_TARGET_HEIGHT - 1u };
        for (uint32_t i = 0u; i < 4u; i++) {
            uint64_t offset = (uint64_t)corner_y[i] * (uint64_t)A630_A099B_TARGET_ROW_BYTES +
                (uint64_t)corner_x[i] * 4u;
            checked++;
            if (pixels[offset + 0u] != 0u || pixels[offset + 1u] != 0u ||
                pixels[offset + 2u] != 0u || pixels[offset + 3u] != 255u) {
                printf("a630: Alpha 0.9.9E: black corner mismatch frame=%u corner=%u BGRA=%u,%u,%u,%u\n",
                    frame, i, pixels[offset], pixels[offset + 1u],
                    pixels[offset + 2u], pixels[offset + 3u]);
                return false;
            }
        }
    }

    if (checked != (has_previous ? 14u : 13u)) {
        printf("a630: Alpha 0.9.9E: internal verification count error frame=%u checked=%u\n",
            frame, checked);
        return false;
    }
    return true;
}

static bool
 a630_a099e_animate_and_present(void)
{
    int32_t x = (int32_t)(A630_A099E_MAX_ORIGIN_X / 2u);
    int32_t y = (int32_t)(A630_A099E_MAX_ORIGIN_Y / 2u);
    int32_t vx = A630_A099E_VELOCITY_X, vy = A630_A099E_VELOCITY_Y;
    uint32_t previous_x = 0u, previous_y = 0u;
    uint32_t hold_frames = A630_A099D_DEFAULT_HOLD_FRAMES;
    uint32_t hold_us;

    for (uint32_t frame = 0u; frame < A630_A099E_FRAME_COUNT; frame++) {
        volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;
        bool has_previous = (frame != 0u);
        bool moving_up = (has_previous && y < (int32_t)previous_y);
        uint32_t origin_x = (uint32_t)x;
        uint32_t origin_y = (uint32_t)y;

        scratch[4] = 0u;
        scratch[8] = 0u;
        a630_a072_clean_to_memory(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
        a630_a093_barrier();

        if (!a630_a099e_queue_frame(frame, origin_x, origin_y, previous_x, previous_y)) {
            printf("a630: Alpha 0.9.9E: render failed at frame=%u; animation stopped without presenting this frame\n",
                frame);
            return false;
        }
        if (!a630_a099e_verify_frame(frame, origin_x, origin_y,
                previous_x, previous_y, has_previous, moving_up)) {
            printf("a630: Alpha 0.9.9E: frame=%u failed readback; animation stopped\n", frame);
            return false;
        }

        MiniIOMobileFramebufferShow((const uint8_t *)(uintptr_t)a630_a099b_target.va,
            A630_A099B_TARGET_WIDTH, A630_A099B_TARGET_HEIGHT, A630_A099B_TARGET_ROW_BYTES);
        a630_a099e_log_frame(frame, origin_x, origin_y);

        previous_x = origin_x;
        previous_y = origin_y;
        a630_a099e_advance_axis(&x, &vx, (int32_t)A630_A099E_MAX_ORIGIN_X);
        a630_a099e_advance_axis(&y, &vy, (int32_t)A630_A099E_MAX_ORIGIN_Y);
        if ((frame + 1u) < A630_A099E_FRAME_COUNT) {
            delay_for_interval(A630_A099E_FRAME_DELAY_US, NSEC_PER_USEC);
        }
    }

    (void)PE_parse_boot_argn("adreno_18d_hold_frames", &hold_frames, sizeof(hold_frames));
    if (hold_frames > A630_A099D_MAX_HOLD_FRAMES) {
        printf("a630: Alpha 0.9.9E: adreno_18d_hold_frames=%u exceeds safe limit; clamping to %u\n",
            hold_frames, A630_A099D_MAX_HOLD_FRAMES);
        hold_frames = A630_A099D_MAX_HOLD_FRAMES;
    }
    hold_us = (uint32_t)(((uint64_t)hold_frames * 1000000ull + 30u) / 60u);
    printf("a630: Alpha 0.9.9E: animation complete, final frame held for %u refresh periods (~%u ms)\n",
        hold_frames, (hold_us + 500u) / 1000u);
    if (hold_us != 0u) delay_for_interval(hold_us, NSEC_PER_USEC);
    return true;
}

static bool
 a630_a099e_stage18e(void)
{
    if (a630_a099e_attempted) {
        printf("a630: Alpha 0.9.9E: Stage 18E is one-shot per boot; refusing a second attempt\n");
        return false;
    }
    a630_a099e_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.9.9E, Stage 18E bouncing red apple\n");
    printf("a630: same 1,016-span Stage 18D apple, 32 frames, solid red on opaque black\n");
    printf("a630: moving across the full safe target area; each prior position is erased before redraw\n");
    printf("a630: using the existing Enchilada A630 2D blitter, CP ring, SMMU map and framebuffer handoff\n");

    if (!a630_a097_complete || !a630_a097_power_ready ||
        !a630_a097_smmu_ready || !a630_a097_zap_authenticated ||
        !a630_a097_cp_ready) {
        printf("a630: Alpha 0.9.9E: Stage 17 completion invariants are not all set; no blitter commands submitted\n");
        return false;
    }
    if (!a630_a099b_console_preflight()) return false;
    if (!a630_a099b_map_target()) return false;
    if (!a630_a099e_ring_preflight()) return false;

    if (!a630_a099e_animate_and_present()) {
        printf("a630: Alpha 0.9.9E: animation did not complete successfully\n");
        return false;
    }
    printf("a630: Alpha 0.9.9E: all %u frames rendered, verified and presented; Stage 18E complete\n",
        A630_A099E_FRAME_COUNT);
    return true;
}

#endif /* HAKIOS_A630_ALPHA099E_INC */
