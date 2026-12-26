/* Enchilada's compact loader arguments. Pure parsing: no device I/O. */
#ifndef HAKIOS_ENCHILADA_UFS_ARGS_H
#define HAKIOS_ENCHILADA_UFS_ARGS_H

struct enchilada_ufs_args { int service, native, write; };

static inline int
enchilada_arg_space(char c)
{
    return c == 0 || c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* -1 absent, 0 off, 1 on, 2 invalid/conflicting; an explicit invalid
 * spelling still counts as present so it can never enable a default. */
static inline int
enchilada_arg_value(const char *args, const char *key)
{
    int result = -1;
    if (!args || !key || !*key) return 2;
    while (*args) {
        while (*args && enchilada_arg_space(*args)) args++;
        const char *end = args, *p = args, *k = key;
        while (*end && !enchilada_arg_space(*end)) end++;
        while (p < end && *k && *p == *k) { p++; k++; }
        if (!*k && (p == end || *p == '=')) {
            int value = (end - p == 2 && *p == '=' && (p[1] == '0' || p[1] == '1')) ? p[1] - '0' : 2;
            if (result != -1 && result != value) return 2;
            result = value;
        }
        args = end;
    }
    return result;
}

static inline struct enchilada_ufs_args
enchilada_ufs_loader_args(const char *cmdline, int is_enchilada)
{
    struct enchilada_ufs_args out = {0, 0, 0};
    if (!is_enchilada) return out;
    int boot = enchilada_arg_value(cmdline, "enchilada_ufs_boot");
    int ufs = enchilada_arg_value(cmdline, "enchilada_ufs");
    if (boot == 2 || ufs == 2 || (boot != 1 && ufs != 1)) return out;
    out.service = enchilada_arg_value(cmdline, "ufs") == -1;
    out.native = enchilada_arg_value(cmdline, "ufs_native") == -1;
    out.write = enchilada_arg_value(cmdline, "ufs_write") == -1;
    return out;
}
#endif
