#ifndef HAKIOS_METAL_PROCESS_SELECTION_H
#define HAKIOS_METAL_PROCESS_SELECTION_H
#include <stddef.h>
#include <string.h>

static inline int hakios_metal_option(const char *args, const char *option) {
    if (!args) return 0;
    size_t option_length = strlen(option);
    for (const char *p = args; *p;) {
        p += strspn(p, " \t\n");
        size_t length = strcspn(p, " \t\n");
        if (length == option_length && memcmp(p, option, length) == 0) return 1;
        p += length;
    }
    return 0;
}

static inline int hakios_poster_metal_requested(const char *args) {
    return hakios_metal_option(args, "poster_metal=1");
}

static inline int hakios_maps_metal_requested(const char *args, const char *name) {
    return name && (strcmp(name, "Maps") == 0 || strcmp(name, "com.apple.MapKit.SnapshotService") == 0) &&
        hakios_metal_option(args, "maps_metal=1");
}

/* Exact boot-argument and process-name matching. Defaults to backboardd. */
static inline int hakios_metal_process_allowed(const char *args, const char *name) {
    if (!name || !*name) return 0;
    if (hakios_maps_metal_requested(args, name)) return 1;
    if (hakios_poster_metal_requested(args))
        return strcmp(name, "PosterBoard") == 0 || strcmp(name, "CollectionsPoster") == 0;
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
