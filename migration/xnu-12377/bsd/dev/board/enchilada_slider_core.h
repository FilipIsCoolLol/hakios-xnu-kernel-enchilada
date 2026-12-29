/* Enchilada GPIO levels in order 24, 52, 126. Each position grounds one contact. */
#ifndef ENCHILADA_SLIDER_CORE_H
#define ENCHILADA_SLIDER_CORE_H
struct enchilada_slider_state { int position, candidate; unsigned count; };
static inline int enchilada_slider_decode(unsigned levels) {
    switch (levels) {
    case 3: return 0; /* top: silent */
    case 5: return 1; /* middle: vibrate */
    case 6: return 2; /* bottom: ring */
    default: return -1;
    }
}
static inline int enchilada_slider_sample(struct enchilada_slider_state *s, unsigned levels) {
    int next = enchilada_slider_decode(levels);
    if (next < 0) { s->candidate = -1; s->count = 0; return 0; }
    if (next != s->candidate) { s->candidate = next; s->count = 1; }
    else if (s->count < 3) ++s->count;
    if (s->count < 3 || next == s->position) return 0;
    s->position = next;
    return 1;
}
#endif
