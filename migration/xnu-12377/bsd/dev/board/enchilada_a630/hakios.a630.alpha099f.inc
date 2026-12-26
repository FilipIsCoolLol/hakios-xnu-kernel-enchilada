/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.9F, Stage 18F.
 *
 * Integrated 2D showcase using only the already verified A630 solid-color
 * 2D blitter and the existing Enchilada Stage 17/18B render-target pipeline.
 * The scene combines the Stage 18C hue/grayscale ramps, Stage 18D apple
 * spans, Stage 18E-style repeated presentation, and new scanline-built
 * circles, triangles, a diamond, a checkerboard, nested rectangles, and a
 * moving disc. Every primitive is reduced to inclusive solid-color 2D fills.
 *
 * No new PM4 packet type, GPU register sequence, texture path, blending path,
 * 3D pipeline, or direct scanout path is introduced.
 */
#ifndef HAKIOS_A630_ALPHA099F_INC
#define HAKIOS_A630_ALPHA099F_INC

extern void loader_log_putc(char c);

#define A630_A099F_FRAME_COUNT              32u
#define A630_A099F_FRAME_DELAY_US           40000u
#define A630_A099F_BLITS_PER_BATCH          A630_A099D_BLITS_PER_BATCH
#define A630_A099F_WORDS_PER_DRAW           A630_A099D_WORDS_PER_DRAW
#define A630_A099F_BATCH_OVERHEAD_WORDS     A630_A099D_BATCH_OVERHEAD_WORDS
#define A630_A099F_BATCH_WORD_BUDGET        ((A630_A099F_BLITS_PER_BATCH * A630_A099F_WORDS_PER_DRAW) + \
                                             A630_A099F_BATCH_OVERHEAD_WORDS)
#define A630_A099F_HUE_DRAWS                A630_A099C_BAR_COUNT
#define A630_A099F_GRAY_DRAWS               A630_A099C_BAR_COUNT
#define A630_A099F_APPLE_DRAWS              A630_A099D_SPAN_COUNT
#define A630_A099F_CIRCLE_ROWS(r)           ((2u * (r)) + 1u)
#define A630_A099F_CIRCLE_DRAWS             (2u * (A630_A099F_CIRCLE_ROWS(92u) + A630_A099F_CIRCLE_ROWS(60u)) + \
                                             A630_A099F_CIRCLE_ROWS(92u) + A630_A099F_CIRCLE_ROWS(34u))
#define A630_A099F_TRIANGLE_ROWS             161u
#define A630_A099F_DIAMOND_ROWS              161u
#define A630_A099F_CHECKER_COLS              24u
#define A630_A099F_CHECKER_ROWS              6u
#define A630_A099F_CHECKER_DRAWS             (A630_A099F_CHECKER_COLS * A630_A099F_CHECKER_ROWS)
#define A630_A099F_SCENE_DRAWS               (1u + 4u + A630_A099F_HUE_DRAWS + A630_A099F_GRAY_DRAWS + \
                                              A630_A099F_APPLE_DRAWS + A630_A099F_CIRCLE_DRAWS + \
                                              (2u * A630_A099F_TRIANGLE_ROWS) + A630_A099F_DIAMOND_ROWS + \
                                              A630_A099F_CHECKER_DRAWS + 8u + 1u)
#define A630_A099F_DISC_RADIUS               22u
#define A630_A099F_DISC_ROWS                 (2u * A630_A099F_DISC_RADIUS + 1u)
#define A630_A099F_DISC_MIN_X                58u
#define A630_A099F_DISC_MAX_X                1021u
#define A630_A099F_DISC_CENTER_Y             2195u
#define A630_A099F_TRACK_TOP                 2168u
#define A630_A099F_TRACK_BOTTOM              2222u
#define A630_A099F_TRACK_COLOR_R             12u
#define A630_A099F_TRACK_COLOR_G             20u
#define A630_A099F_TRACK_COLOR_B             36u
#define A630_A099F_DISC_COLOR_R              255u
#define A630_A099F_DISC_COLOR_G              180u
#define A630_A099F_DISC_COLOR_B              0u
#define A630_A099F_DEFAULT_HOLD_FRAMES       180u
#define A630_A099F_MAX_HOLD_FRAMES           180u
#define A630_A099F_BACKGROUND_R              8u
#define A630_A099F_BACKGROUND_G              10u
#define A630_A099F_BACKGROUND_B              20u
#define A630_A099F_APPLE_X                   A630_A099D_ICON_ORIGIN_X
#define A630_A099F_APPLE_Y                   260u
#define A630_A099F_APPLE_VERIFY_INDEX        (A630_A099D_SPAN_COUNT / 2u)
#define A630_A099F_HUE_Y                     32u
#define A630_A099F_GRAY_Y                    152u
#define A630_A099F_HUE_X                     A630_A099C_MARGIN_X
#define A630_A099F_GRAY_X                    A630_A099C_MARGIN_X
#define A630_A099F_HUE_BAR_WIDTH             A630_A099C_BAR_WIDTH
#define A630_A099F_GRAY_BAR_WIDTH            A630_A099C_BAR_WIDTH
#define A630_A099F_CIRCLE_CY                1450u
#define A630_A099F_LEFT_CIRCLE_CX            180u
#define A630_A099F_MIDDLE_CIRCLE_CX          540u
#define A630_A099F_RIGHT_CIRCLE_CX           900u
#define A630_A099F_SHAPE_TOP                 1585u
#define A630_A099F_SHAPE_HEIGHT              160u
#define A630_A099F_SHAPE_HALF_WIDTH           90u
#define A630_A099F_DIAMOND_CY                1685u
#define A630_A099F_DIAMOND_RADIUS             80u
#define A630_A099F_DIAMOND_HALF_WIDTH        100u
#define A630_A099F_CHECKER_LEFT              108u
#define A630_A099F_CHECKER_TOP               1840u
#define A630_A099F_CHECKER_CELL_W             36u
#define A630_A099F_CHECKER_CELL_H             32u
#define A630_A099F_RECT_TOP                  2035u
#define A630_A099F_RECT_BOTTOM               2095u

_Static_assert(A630_A099F_SCENE_DRAWS == 3035u,
    "Stage 18F integrated scene operation count changed; update tests and preflight");
_Static_assert(A630_A099F_BATCH_WORD_BUDGET < (A630_A097_GPU_RING_WORDS / 2u),
    "Stage 18F PM4 batch must stay below half of the CP ring");
_Static_assert(A630_A099F_APPLE_X + A630_A099D_ICON_WIDTH <= A630_A099B_TARGET_WIDTH,
    "Stage 18F apple must fit horizontally in the render target");
_Static_assert(A630_A099F_APPLE_Y + A630_A099D_ICON_HEIGHT <= A630_A099B_TARGET_HEIGHT,
    "Stage 18F apple must fit vertically in the render target");
_Static_assert(A630_A099F_TRACK_BOTTOM < A630_A099B_TARGET_HEIGHT,
    "Stage 18F moving-disc track must fit vertically in the render target");

struct a630_a099f_batch_state {
    uint32_t frame;
    uint32_t batch;
    uint32_t draws_in_batch;
    uint32_t draws_total;
};

static bool a630_a099f_attempted;

static uint32_t
 a630_a099f_isqrt(uint32_t value)
{
    uint32_t low = 0u, high = 256u;

    while (low < high) {
        uint32_t middle = low + ((high - low + 1u) / 2u);
        if (middle != 0u && middle <= value / middle) low = middle;
        else high = middle - 1u;
    }
    return low;
}

/* Same proven Stage 18E CP-ring completion protocol, with Stage 18F logs. */
static bool
 a630_a099f_ring_run(uint32_t frame, uint32_t batch)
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
        printf("a630: Alpha 0.9.9F: CP failed frame=%u batch=%u RPTR=%u expected=%u\n",
            frame, batch, taken, end);
        printf("a630: Alpha 0.9.9F: CP RBBM=%#x fault=%#x irq=%#x protect=%#x\n",
            status, fault,
            a630_a097_gpu_rd(A630_A097_CP_INTERRUPT_STATUS),
            a630_a097_gpu_rd(A630_A097_CP_PROTECT_STATUS));
        return false;
    }
    if ((a630_a093_read(a630_a093_smmu,
            A630_A093_SMMU_CB_BASE + A630_A093_SMMU_CB_FSR) & ~0x600u) != 0u ||
        a630_a07_smmu_read(A630_A07_SMMU_SGFSR) != 0u) {
        printf("a630: Alpha 0.9.9F: SMMU fault after frame=%u batch=%u\n", frame, batch);
        return false;
    }
    return true;
}

/* Queue one inclusive opaque rectangle through the known 2D blitter path. */
static bool
 a630_a099f_emit_rect(struct a630_a099f_batch_state *state,
     uint32_t left, uint32_t top, uint32_t right, uint32_t bottom,
     uint32_t red, uint32_t green, uint32_t blue, bool final_draw)
{
    if (state == NULL || left > right || top > bottom ||
        right >= A630_A099B_TARGET_WIDTH || bottom >= A630_A099B_TARGET_HEIGHT) {
        printf("a630: Alpha 0.9.9F: refusing out-of-bounds rectangle (%u,%u)-(%u,%u)\n",
            left, top, right, bottom);
        return false;
    }

    if (state->draws_in_batch == 0u && state->batch == 0u) {
        a630_a097_ring_command(A630_A099B_CP_SET_MARKER, 1u);
        a630_a097_ring_word(15u);
        a630_a099b_ring_register(A630_A099B_RB_CCU_CNTL, 0x10000000u);
    }
    a630_a099c_ring_fill_rect(left, top, right, bottom, red, green, blue);
    state->draws_in_batch++;
    state->draws_total++;

    if (state->draws_in_batch == A630_A099F_BLITS_PER_BATCH || final_draw) {
        if (final_draw) {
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
        if (!a630_a099f_ring_run(state->frame, state->batch)) return false;
        state->batch++;
        state->draws_in_batch = 0u;
    }
    return true;
}

static bool
 a630_a099f_emit_disc(struct a630_a099f_batch_state *state,
     uint32_t center_x, uint32_t center_y, uint32_t radius,
     uint32_t red, uint32_t green, uint32_t blue, bool final_draw)
{
    uint32_t radius_squared = radius * radius;

    for (int32_t dy = -(int32_t)radius; dy <= (int32_t)radius; dy++) {
        uint32_t dy_squared = (uint32_t)(dy * dy);
        uint32_t half_width = a630_a099f_isqrt(radius_squared - dy_squared);
        uint32_t y = (uint32_t)((int32_t)center_y + dy);
        uint32_t left = center_x - half_width;
        uint32_t right = center_x + half_width;
        bool last = final_draw && (dy == (int32_t)radius);
        if (!a630_a099f_emit_rect(state, left, y, right, y,
                red, green, blue, last)) return false;
    }
    return true;
}

static bool
 a630_a099f_emit_triangle(struct a630_a099f_batch_state *state,
     uint32_t center_x, uint32_t top, uint32_t height, uint32_t half_width,
     uint32_t red, uint32_t green, uint32_t blue, bool inverted)
{
    for (uint32_t row = 0u; row <= height; row++) {
        uint32_t active = inverted ? (height - row) : row;
        uint32_t half = (active * half_width) / height;
        uint32_t y = top + row;
        if (!a630_a099f_emit_rect(state, center_x - half, y, center_x + half, y,
                red, green, blue, false)) return false;
    }
    return true;
}

static bool
 a630_a099f_emit_diamond(struct a630_a099f_batch_state *state,
     uint32_t center_x, uint32_t center_y, uint32_t vertical_radius,
     uint32_t half_width, uint32_t red, uint32_t green, uint32_t blue)
{
    for (int32_t dy = -(int32_t)vertical_radius; dy <= (int32_t)vertical_radius; dy++) {
        uint32_t active = vertical_radius - (uint32_t)(dy < 0 ? -dy : dy);
        uint32_t half = (active * half_width) / vertical_radius;
        uint32_t y = (uint32_t)((int32_t)center_y + dy);
        if (!a630_a099f_emit_rect(state, center_x - half, y, center_x + half, y,
                red, green, blue, false)) return false;
    }
    return true;
}

static bool
 a630_a099f_draw_scene(struct a630_a099f_batch_state *state)
{
    uint32_t red, green, blue;

    if (!a630_a099f_emit_rect(state, 0u, 0u,
            A630_A099B_TARGET_WIDTH - 1u, A630_A099B_TARGET_HEIGHT - 1u,
            A630_A099F_BACKGROUND_R, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_B, false)) return false;

    /* Four-sided outline around the two colour calibration strips. */
    if (!a630_a099f_emit_rect(state, 12u, 12u, 1067u, 15u, 0u, 190u, 255u, false) ||
        !a630_a099f_emit_rect(state, 12u, 216u, 1067u, 219u, 0u, 190u, 255u, false) ||
        !a630_a099f_emit_rect(state, 12u, 12u, 15u, 219u, 0u, 190u, 255u, false) ||
        !a630_a099f_emit_rect(state, 1064u, 12u, 1067u, 219u, 0u, 190u, 255u, false)) return false;

    /* Stage 18C's 256-step HSV hue ramp and 256-step grayscale ramp. */
    for (uint32_t i = 0u; i < A630_A099C_BAR_COUNT; i++) {
        uint32_t left = A630_A099F_HUE_X + i * A630_A099F_HUE_BAR_WIDTH;
        uint32_t right = left + A630_A099F_HUE_BAR_WIDTH - 1u;
        a630_a099c_hue_rgb(i, &red, &green, &blue);
        if (!a630_a099f_emit_rect(state, left, A630_A099F_HUE_Y,
                right, 127u, red, green, blue, false)) return false;
    }
    for (uint32_t i = 0u; i < A630_A099C_BAR_COUNT; i++) {
        uint32_t left = A630_A099F_GRAY_X + i * A630_A099F_GRAY_BAR_WIDTH;
        uint32_t right = left + A630_A099F_GRAY_BAR_WIDTH - 1u;
        if (!a630_a099f_emit_rect(state, left, A630_A099F_GRAY_Y,
                right, 207u, i, i, i, false)) return false;
    }

    /* Stage 18D apple, unchanged shape and solid-red pixel format. */
    for (uint32_t i = 0u; i < A630_A099D_SPAN_COUNT; i++) {
        const struct a630_a099d_span *span = &a630_a099d_spans[i];
        if (!a630_a099f_emit_rect(state,
                A630_A099F_APPLE_X + (uint32_t)span->left,
                A630_A099F_APPLE_Y + (uint32_t)span->y,
                A630_A099F_APPLE_X + (uint32_t)span->right,
                A630_A099F_APPLE_Y + (uint32_t)span->y,
                255u, 0u, 0u, false)) return false;
    }

    /* Three circular tests: two rings and one two-colour filled disc. */
    if (!a630_a099f_emit_disc(state, A630_A099F_LEFT_CIRCLE_CX,
            A630_A099F_CIRCLE_CY, 92u, 0u, 210u, 255u, false) ||
        !a630_a099f_emit_disc(state, A630_A099F_LEFT_CIRCLE_CX,
            A630_A099F_CIRCLE_CY, 60u,
            A630_A099F_BACKGROUND_R, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_B, false) ||
        !a630_a099f_emit_disc(state, A630_A099F_MIDDLE_CIRCLE_CX,
            A630_A099F_CIRCLE_CY, 92u, 30u, 220u, 80u, false) ||
        !a630_a099f_emit_disc(state, A630_A099F_MIDDLE_CIRCLE_CX,
            A630_A099F_CIRCLE_CY, 34u, 255u, 220u, 30u, false) ||
        !a630_a099f_emit_disc(state, A630_A099F_RIGHT_CIRCLE_CX,
            A630_A099F_CIRCLE_CY, 92u, 230u, 40u, 220u, false) ||
        !a630_a099f_emit_disc(state, A630_A099F_RIGHT_CIRCLE_CX,
            A630_A099F_CIRCLE_CY, 60u,
            A630_A099F_BACKGROUND_R, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_B, false)) return false;

    /* Scanline-built triangle, inverted triangle and diamond. */
    if (!a630_a099f_emit_triangle(state, 180u, A630_A099F_SHAPE_TOP,
            A630_A099F_SHAPE_HEIGHT, A630_A099F_SHAPE_HALF_WIDTH,
            255u, 100u, 15u, false) ||
        !a630_a099f_emit_triangle(state, 900u, A630_A099F_SHAPE_TOP,
            A630_A099F_SHAPE_HEIGHT, A630_A099F_SHAPE_HALF_WIDTH,
            40u, 120u, 255u, true) ||
        !a630_a099f_emit_diamond(state, 540u, A630_A099F_DIAMOND_CY,
            A630_A099F_DIAMOND_RADIUS, A630_A099F_DIAMOND_HALF_WIDTH,
            180u, 50u, 230u)) return false;

    /* Checkerboard with alternating opaque light/dark tiles. */
    for (uint32_t row = 0u; row < A630_A099F_CHECKER_ROWS; row++) {
        for (uint32_t col = 0u; col < A630_A099F_CHECKER_COLS; col++) {
            bool light = ((row + col) & 1u) == 0u;
            if (!a630_a099f_emit_rect(state,
                    A630_A099F_CHECKER_LEFT + col * A630_A099F_CHECKER_CELL_W,
                    A630_A099F_CHECKER_TOP + row * A630_A099F_CHECKER_CELL_H,
                    A630_A099F_CHECKER_LEFT + (col + 1u) * A630_A099F_CHECKER_CELL_W - 1u,
                    A630_A099F_CHECKER_TOP + (row + 1u) * A630_A099F_CHECKER_CELL_H - 1u,
                    light ? 225u : 25u, light ? 235u : 45u,
                    light ? 245u : 75u, false)) return false;
        }
    }

    /* New overlapping/nested rectangle and crosshair tests. */
    if (!a630_a099f_emit_rect(state, 120u, A630_A099F_RECT_TOP,
            440u, A630_A099F_RECT_BOTTOM, 20u, 220u, 140u, false) ||
        !a630_a099f_emit_rect(state, 132u, A630_A099F_RECT_TOP + 12u,
            428u, A630_A099F_RECT_BOTTOM - 12u,
            A630_A099F_BACKGROUND_R, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_B, false) ||
        !a630_a099f_emit_rect(state, 640u, A630_A099F_RECT_TOP,
            960u, A630_A099F_RECT_BOTTOM, 240u, 180u, 20u, false) ||
        !a630_a099f_emit_rect(state, 652u, A630_A099F_RECT_TOP + 12u,
            948u, A630_A099F_RECT_BOTTOM - 12u,
            A630_A099F_BACKGROUND_R, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_B, false) ||
        !a630_a099f_emit_rect(state, 535u, A630_A099F_RECT_TOP,
            545u, A630_A099F_RECT_BOTTOM, 255u, 255u, 255u, false) ||
        !a630_a099f_emit_rect(state, 470u, 2060u,
            610u, 2068u, 255u, 255u, 255u, false) ||
        !a630_a099f_emit_rect(state, 470u, 2080u,
            610u, 2088u, 255u, 255u, 255u, false) ||
        !a630_a099f_emit_rect(state, 470u, 2100u,
            610u, 2108u, 255u, 255u, 255u, false)) return false;

    /* Reserve a flat track for the independently animated moving disc. */
    return a630_a099f_emit_rect(state, 36u, A630_A099F_TRACK_TOP,
        1043u, A630_A099F_TRACK_BOTTOM,
        A630_A099F_TRACK_COLOR_R, A630_A099F_TRACK_COLOR_G,
        A630_A099F_TRACK_COLOR_B, true);
}

static void
 a630_a099f_log_frame(uint32_t frame, uint32_t center_x)
{
    char line[144];
    snprintf(line, sizeof(line),
        "a630: Alpha 0.9.9F: moving-disc frame %u/%u at x=%u, readback passed\n",
        frame + 1u, A630_A099F_FRAME_COUNT, center_x);
    for (const char *p = line; *p != '\0'; p++) loader_log_putc(*p);
}

static bool
 a630_a099f_verify_tags(uint32_t frame)
{
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;
    a630_a094_cache_invalidate(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    if (scratch[8] != A630_A099B_COLOR_FLUSH_TAG ||
        scratch[4] != A630_A099B_CACHE_FLUSH_TAG) {
        printf("a630: Alpha 0.9.9F: flush tags invalid after frame=%u color=%#x cache=%#x\n",
            frame, scratch[8], scratch[4]);
        return false;
    }
    return true;
}

static uint8_t
 a630_a099f_pixel(const volatile uint8_t *pixels, uint32_t x, uint32_t y, uint32_t channel)
{
    uint64_t offset = (uint64_t)y * (uint64_t)A630_A099B_TARGET_ROW_BYTES +
        (uint64_t)x * 4u + channel;
    return pixels[offset];
}

static bool
 a630_a099f_expect_pixel(const volatile uint8_t *pixels, uint32_t x, uint32_t y,
     uint8_t b, uint8_t g, uint8_t r, uint8_t a, const char *label)
{
    uint8_t actual_b = a630_a099f_pixel(pixels, x, y, 0u);
    uint8_t actual_g = a630_a099f_pixel(pixels, x, y, 1u);
    uint8_t actual_r = a630_a099f_pixel(pixels, x, y, 2u);
    uint8_t actual_a = a630_a099f_pixel(pixels, x, y, 3u);
    if (actual_b != b || actual_g != g || actual_r != r || actual_a != a) {
        printf("a630: Alpha 0.9.9F: %s readback mismatch at (%u,%u), BGRA=%u,%u,%u,%u\n",
            label, x, y, actual_b, actual_g, actual_r, actual_a);
        return false;
    }
    return true;
}

static bool
 a630_a099f_verify_scene(uint32_t total_draws, uint32_t batches)
{
    const volatile uint8_t *pixels;
    uint32_t expected_red, expected_green, expected_blue;
    const struct a630_a099d_span *apple_span;
    uint32_t apple_y, apple_x;

    if (!a630_a099f_verify_tags(0u)) return false;
    a630_a094_cache_invalidate(a630_a099b_target.va, a630_a099b_target.alloc_bytes);
    pixels = (const volatile uint8_t *)(uintptr_t)a630_a099b_target.va;

    a630_a099c_hue_rgb(64u, &expected_red, &expected_green, &expected_blue);
    if (!a630_a099f_expect_pixel(pixels,
            A630_A099F_HUE_X + 64u * A630_A099F_HUE_BAR_WIDTH + 1u,
            A630_A099F_HUE_Y + 12u,
            (uint8_t)expected_blue, (uint8_t)expected_green,
            (uint8_t)expected_red, 255u, "HSV ramp")) return false;
    if (!a630_a099f_expect_pixel(pixels,
            A630_A099F_GRAY_X + 128u * A630_A099F_GRAY_BAR_WIDTH + 1u,
            A630_A099F_GRAY_Y + 12u, 128u, 128u, 128u, 255u,
            "grayscale ramp")) return false;

    apple_span = &a630_a099d_spans[A630_A099F_APPLE_VERIFY_INDEX];
    apple_y = A630_A099F_APPLE_Y + (uint32_t)apple_span->y;
    apple_x = A630_A099F_APPLE_X +
        ((uint32_t)apple_span->left + (uint32_t)apple_span->right) / 2u;
    if (!a630_a099f_expect_pixel(pixels, apple_x, apple_y,
            0u, 0u, 255u, 255u, "Stage 18D apple")) return false;

    if (!a630_a099f_expect_pixel(pixels,
            A630_A099F_LEFT_CIRCLE_CX, A630_A099F_CIRCLE_CY,
            A630_A099F_BACKGROUND_B, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_R, 255u, "left ring hole") ||
        !a630_a099f_expect_pixel(pixels,
            A630_A099F_LEFT_CIRCLE_CX + 80u, A630_A099F_CIRCLE_CY,
            255u, 210u, 0u, 255u, "left ring") ||
        !a630_a099f_expect_pixel(pixels,
            A630_A099F_MIDDLE_CIRCLE_CX, A630_A099F_CIRCLE_CY,
            30u, 220u, 255u, 255u, "middle disc center") ||
        !a630_a099f_expect_pixel(pixels,
            A630_A099F_RIGHT_CIRCLE_CX + 80u, A630_A099F_CIRCLE_CY,
            220u, 40u, 230u, 255u, "right ring")) return false;

    if (!a630_a099f_expect_pixel(pixels, 180u, A630_A099F_SHAPE_TOP + 80u,
            15u, 100u, 255u, 255u, "triangle") ||
        !a630_a099f_expect_pixel(pixels, 900u, A630_A099F_SHAPE_TOP + 80u,
            255u, 120u, 40u, 255u, "inverted triangle") ||
        !a630_a099f_expect_pixel(pixels, 540u, A630_A099F_DIAMOND_CY,
            230u, 50u, 180u, 255u, "diamond") ||
        !a630_a099f_expect_pixel(pixels, A630_A099F_CHECKER_LEFT + 8u,
            A630_A099F_CHECKER_TOP + 8u, 245u, 235u, 225u, 255u,
            "checkerboard light tile") ||
        !a630_a099f_expect_pixel(pixels, A630_A099F_CHECKER_LEFT + 44u,
            A630_A099F_CHECKER_TOP + 8u, 75u, 45u, 25u, 255u,
            "checkerboard dark tile")) return false;

    if (!a630_a099f_expect_pixel(pixels, 2u, 2u,
            A630_A099F_BACKGROUND_B, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_R, 255u, "full-target clear") ||
        !a630_a099f_expect_pixel(pixels, 124u, A630_A099F_RECT_TOP + 4u,
            140u, 220u, 20u, 255u, "nested rectangle outline") ||
        !a630_a099f_expect_pixel(pixels, 300u, A630_A099F_RECT_TOP + 30u,
            A630_A099F_BACKGROUND_B, A630_A099F_BACKGROUND_G,
            A630_A099F_BACKGROUND_R, 255u, "nested rectangle interior")) return false;

    if (total_draws != A630_A099F_SCENE_DRAWS ||
        batches != ((A630_A099F_SCENE_DRAWS + A630_A099F_BLITS_PER_BATCH - 1u) /
                    A630_A099F_BLITS_PER_BATCH)) {
        printf("a630: Alpha 0.9.9F: scene accounting mismatch draws=%u batches=%u\n",
            total_draws, batches);
        return false;
    }
    return true;
}

static bool
 a630_a099f_verify_disc(uint32_t frame, uint32_t center_x,
     bool has_previous, uint32_t previous_x)
{
    const volatile uint8_t *pixels;
    a630_a094_cache_invalidate(a630_a099b_target.va, a630_a099b_target.alloc_bytes);
    pixels = (const volatile uint8_t *)(uintptr_t)a630_a099b_target.va;

    if (!a630_a099f_expect_pixel(pixels, center_x, A630_A099F_DISC_CENTER_Y,
            A630_A099F_DISC_COLOR_B, A630_A099F_DISC_COLOR_G,
            A630_A099F_DISC_COLOR_R, 255u, "moving disc center")) return false;
    if (!a630_a099f_expect_pixel(pixels, center_x + 16u, A630_A099F_DISC_CENTER_Y,
            A630_A099F_DISC_COLOR_B, A630_A099F_DISC_COLOR_G,
            A630_A099F_DISC_COLOR_R, 255u, "moving disc interior")) return false;
    if (has_previous && !a630_a099f_expect_pixel(pixels, previous_x,
            A630_A099F_DISC_CENTER_Y,
            A630_A099F_TRACK_COLOR_B, A630_A099F_TRACK_COLOR_G,
            A630_A099F_TRACK_COLOR_R, 255u, "previous disc erase")) {
        printf("a630: Alpha 0.9.9F: old-disc erase failed at frame=%u\n", frame);
        return false;
    }
    return true;
}

static bool
 a630_a099f_draw_animation_frame(uint32_t frame, uint32_t center_x,
     uint32_t previous_x, bool has_previous)
{
    struct a630_a099f_batch_state state = { frame, 0u, 0u, 0u };
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;

    scratch[4] = 0u;
    scratch[8] = 0u;
    a630_a072_clean_to_memory(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    a630_a093_barrier();

    if (has_previous && !a630_a099f_emit_rect(&state,
            previous_x - A630_A099F_DISC_RADIUS,
            A630_A099F_DISC_CENTER_Y - A630_A099F_DISC_RADIUS,
            previous_x + A630_A099F_DISC_RADIUS,
            A630_A099F_DISC_CENTER_Y + A630_A099F_DISC_RADIUS,
            A630_A099F_TRACK_COLOR_R, A630_A099F_TRACK_COLOR_G,
            A630_A099F_TRACK_COLOR_B, false)) return false;

    if (!a630_a099f_emit_disc(&state, center_x, A630_A099F_DISC_CENTER_Y,
            A630_A099F_DISC_RADIUS, A630_A099F_DISC_COLOR_R,
            A630_A099F_DISC_COLOR_G, A630_A099F_DISC_COLOR_B, true)) return false;

    if (!a630_a099f_verify_tags(frame) ||
        !a630_a099f_verify_disc(frame, center_x, has_previous, previous_x)) return false;
    MiniIOMobileFramebufferShow((const uint8_t *)(uintptr_t)a630_a099b_target.va,
        A630_A099B_TARGET_WIDTH, A630_A099B_TARGET_HEIGHT, A630_A099B_TARGET_ROW_BYTES);
    a630_a099f_log_frame(frame, center_x);
    return true;
}

static bool
 a630_a099f_render_composite(void)
{
    struct a630_a099f_batch_state state = { 0u, 0u, 0u, 0u };
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;
    uint32_t expected_batches = (A630_A099F_SCENE_DRAWS + A630_A099F_BLITS_PER_BATCH - 1u) /
        A630_A099F_BLITS_PER_BATCH;

    scratch[4] = 0u;
    scratch[8] = 0u;
    a630_a072_clean_to_memory(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    a630_a093_barrier();

    if (!a630_a099f_draw_scene(&state)) {
        printf("a630: Alpha 0.9.9F: composite scene submission failed at draw=%u\n",
            state.draws_total);
        return false;
    }
    if (!a630_a099f_verify_scene(state.draws_total, state.batch)) return false;

    printf("a630: Alpha 0.9.9F: composite scene verified, draws=%u batches=%u; presenting native 1080x2280 frame\n",
        state.draws_total, state.batch);
    if (state.batch != expected_batches) return false;
    return true;
}

static bool
 a630_a099f_animate_disc(void)
{
    int32_t x = 60;
    int32_t velocity = 80;
    const int32_t maximum = (int32_t)A630_A099F_DISC_MAX_X;

    for (uint32_t frame = 0u; frame < A630_A099F_FRAME_COUNT; frame++) {
        uint32_t center_x = (uint32_t)x;
        uint32_t previous_x = (frame == 0u) ? 0u : (uint32_t)(x - velocity);
        bool has_previous = (frame != 0u);

        /* Track the previous committed location explicitly across reflections. */
        static uint32_t committed_previous_x;
        previous_x = committed_previous_x;
        if (!a630_a099f_draw_animation_frame(frame, center_x,
                previous_x, has_previous)) {
            printf("a630: Alpha 0.9.9F: animation stopped at frame=%u, previous frame remains presented\n",
                frame);
            return false;
        }
        committed_previous_x = center_x;

        x += velocity;
        if (x > maximum) {
            x = maximum - (x - maximum);
            velocity = -velocity;
        } else if (x < (int32_t)A630_A099F_DISC_MIN_X) {
            x = (int32_t)A630_A099F_DISC_MIN_X +
                ((int32_t)A630_A099F_DISC_MIN_X - x);
            velocity = -velocity;
        }
        if ((frame + 1u) < A630_A099F_FRAME_COUNT) {
            delay_for_interval(A630_A099F_FRAME_DELAY_US, NSEC_PER_USEC);
        }
    }
    return true;
}

static bool
 a630_a099f_stage18f(void)
{
    uint32_t hold_frames = A630_A099F_DEFAULT_HOLD_FRAMES;
    uint32_t hold_us;

    if (a630_a099f_attempted) {
        printf("a630: Alpha 0.9.9F: Stage 18F is one-shot per boot; refusing a second attempt\n");
        return false;
    }
    a630_a099f_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.9.9F, Stage 18F integrated 2D showcase\n");
    printf("a630: combining the 256-step HSV ramp, 256-step grayscale ramp, original 1,016-span apple and Stage 18E-style frame presentation\n");
    printf("a630: adding scanline circles, triangles, a diamond, checkerboard, nested rectangles, crosshair and a moving disc\n");
    printf("a630: using only the established solid-color 2D blitter, CP ring, SMMU mapping and framebuffer handoff\n");

    if (!a630_a097_complete || !a630_a097_power_ready ||
        !a630_a097_smmu_ready || !a630_a097_zap_authenticated ||
        !a630_a097_cp_ready) {
        printf("a630: Alpha 0.9.9F: Stage 17 completion invariants are not all set; no blitter commands submitted\n");
        return false;
    }
    if (!a630_a099b_console_preflight() || !a630_a099b_map_target()) return false;
    if (((a630_a097_ring_write + A630_A097_GPU_RING_WORDS -
            a630_a097_ring_sent) % A630_A097_GPU_RING_WORDS) != 0u) {
        printf("a630: Alpha 0.9.9F: CP ring not empty at start; refusing Stage 18F\n");
        return false;
    }
    printf("a630: Alpha 0.9.9F: scene preflight passed, draws=%u batches=%u max_batch_words=%u ring=%u words\n",
        A630_A099F_SCENE_DRAWS,
        (A630_A099F_SCENE_DRAWS + A630_A099F_BLITS_PER_BATCH - 1u) / A630_A099F_BLITS_PER_BATCH,
        A630_A099F_BATCH_WORD_BUDGET, A630_A097_GPU_RING_WORDS);

    if (!a630_a099f_render_composite()) {
        printf("a630: Alpha 0.9.9F: composite scene failed verification; animation not started\n");
        return false;
    }
    if (!a630_a099f_animate_disc()) {
        printf("a630: Alpha 0.9.9F: moving-disc animation did not complete\n");
        return false;
    }

    (void)PE_parse_boot_argn("adreno_18_hold_frames", &hold_frames, sizeof(hold_frames));
    if (hold_frames > A630_A099F_MAX_HOLD_FRAMES) {
        printf("a630: Alpha 0.9.9F: adreno_18_hold_frames=%u exceeds safe limit; clamping to %u\n",
            hold_frames, A630_A099F_MAX_HOLD_FRAMES);
        hold_frames = A630_A099F_MAX_HOLD_FRAMES;
    }
    hold_us = (uint32_t)(((uint64_t)hold_frames * 1000000ull + 30u) / 60u);
    printf("a630: Alpha 0.9.9F: all scene checks and %u animation frames passed; final hold %u refresh periods (~%u ms)\n",
        A630_A099F_FRAME_COUNT, hold_frames, (hold_us + 500u) / 1000u);
    if (hold_us != 0u) delay_for_interval(hold_us, NSEC_PER_USEC);
    printf("a630: Alpha 0.9.9F: Stage 18F complete; no new PM4 packet types or 3D operations used\n");
    return true;
}

#endif /* HAKIOS_A630_ALPHA099F_INC */
