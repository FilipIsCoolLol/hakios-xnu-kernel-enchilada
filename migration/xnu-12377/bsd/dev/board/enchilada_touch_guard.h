/* One touch worker; stop prevents it from starting another hardware operation. */
#ifndef ENCHILADA_TOUCH_GUARD_H
#define ENCHILADA_TOUCH_GUARD_H
#include <stdbool.h>
#include <stdint.h>
struct enchilada_touch_guard { uint32_t stopping, busy; };
static inline bool enchilada_touch_begin(struct enchilada_touch_guard *g) {
    __atomic_store_n(&g->busy, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&g->stopping, __ATOMIC_SEQ_CST)) {
        __atomic_store_n(&g->busy, 0, __ATOMIC_SEQ_CST);
        return false;
    }
    return true;
}
static inline void enchilada_touch_end(struct enchilada_touch_guard *g) {
    __atomic_store_n(&g->busy, 0, __ATOMIC_SEQ_CST);
}
static inline void enchilada_touch_stop(struct enchilada_touch_guard *g) {
    __atomic_store_n(&g->stopping, 1, __ATOMIC_SEQ_CST);
}
#endif
