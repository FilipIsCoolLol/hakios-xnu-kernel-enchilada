#ifndef HAKIOS_METAL_PROCESS_SELECTION_H
#define HAKIOS_METAL_PROCESS_SELECTION_H
#include <stddef.h>
#include <string.h>
/* Exact boot-argument and process-name matching. Defaults to backboardd. */
static inline int hakios_metal_process_allowed(const char *args, const char *name) {
    if (!name || !*name) return 0;
    if (strcmp(name, "backboardd") == 0) return 1;
    if (!args) return 0;
    for (const char *p = args; *p;) {
        while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        const char *end = p;
        while (*end && *end != ' ' && *end != '\t' && *end != '\n') end++;
        if ((size_t)(end-p) == 11 && memcmp(p, "metal_all=1", 11) == 0) return 1;
        if (end-p > 12 && memcmp(p, "metal_procs=", 12) == 0) {
            const char *q = p + 12;
            while (q < end) {
                const char *next = q;
                while (next < end && *next != ',') next++;
                if ((size_t)(next-q) == strlen(name) && memcmp(q, name, next-q) == 0) return 1;
                q = next < end ? next + 1 : end;
            }
        }
        p = end;
    }
    return 0;
}
#endif
