/* Enchilada RMI contacts -> HakiOS input events; no hardware access.
 * One caller owns a state at a time. Do not publish a failed or partial read
 * as an empty frame: that would incorrectly lift every active finger.
 */
#ifndef HAKIOS_ENCHILADA_TOUCH_EVENTS_H
#define HAKIOS_ENCHILADA_TOUCH_EVENTS_H
#include <sys/board/input.h>
#include "enchilada_rmi4.h"
#include "enchilada_touch_board.h"

struct enchilada_touch_events {
    uint32_t live, x[32], y[32];
};
typedef void (*enchilada_touch_emit)(void *, uint32_t, uint32_t, uint32_t, uint32_t);

/* Kernel adapter: the caller must pass a complete successfully read frame. */
int enchilada_touch_deliver(struct enchilada_touch_events *, const struct ftb_map *,
                           const struct rmi_contact *, unsigned);

/* Return 0 for an invalid frame, with no events or state changes. */
static inline int
enchilada_touch_publish(struct enchilada_touch_events *state, const struct ftb_map *map,
                        const struct rmi_contact *contacts, unsigned count,
                        enchilada_touch_emit emit, void *ctx)
{
    uint32_t live = 0;
    if (!state || !map || !emit || count > RMI_MAX_OBJECTS || (count && !contacts)) return 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned id = contacts[i].id;
        if (id >= 32 || (live & (1u << id))) return 0;
        live |= 1u << id;
    }
    for (unsigned i = 0; i < count; i++) {
        unsigned id = contacts[i].id, px, py;
        uint32_t bit = 1u << id;
        ftb_map_panel(map, contacts[i].x, contacts[i].y, &px, &py);
        uint32_t x = (uint32_t)((uint64_t)px * 65535u / (FTB_PANEL_W - 1));
        uint32_t y = (uint32_t)((uint64_t)py * 65535u / (FTB_PANEL_H - 1));
        emit(ctx, state->live & bit ? HAKIOS_TOUCH_MOVE : HAKIOS_TOUCH_DOWN, id, x, y);
        state->x[id] = x;
        state->y[id] = y;
    }
    uint32_t lifted = state->live & ~live;
    for (unsigned id = 0; id < 32; id++) {
        if (lifted & (1u << id)) emit(ctx, HAKIOS_TOUCH_UP, id, state->x[id], state->y[id]);
    }
    state->live = live;
    return 1;
}
#endif
