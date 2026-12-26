/* Enchilada's RMI input bridge. It does not initialize or poll hardware. */
#include <sys/types.h>
#include <stdbool.h>
#include "enchilada_touch_events.h"
#ifndef KERNEL
/* Host-test stand-in; the kernel gets the declaration from board/input.h. */
extern void hakios_touch_post(uint32_t, uint32_t, uint32_t, uint32_t);
#endif

static void
post(void *unused, uint32_t type, uint32_t id, uint32_t x, uint32_t y)
{
    (void)unused;
    hakios_touch_post(type, id, x, y);
}

int
enchilada_touch_deliver(struct enchilada_touch_events *state, const struct ftb_map *map,
                        const struct rmi_contact *contacts, unsigned count)
{
    return enchilada_touch_publish(state, map, contacts, count, post, NULL);
}
