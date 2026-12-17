/* Host regression checks for the real init command runner and UFS mount-point helper.
 * execve, stat and the synthetic-directory sysctl are mocked; no phone is contacted.
 * From the repository root:
 *   cc -O1 -ffunction-sections -fdata-sections -fno-builtin -I userland/libmini
 *      tools/test-ufs-init.c -Wl,--gc-sections -o /tmp/test-ufs-init
 *   /tmp/test-ufs-init
 */
#include "mini.h"

static int mock_stat(const char *, struct stat *);
static int mock_execve(const char *, char *const [], char *const []);
static int mock_errno = 2;
#define stat(path, info) mock_stat(path, info)
#define execve(path, argv, envp) mock_execve(path, argv, envp)
#define errno mock_errno
#define main hakios_init_main
#define printf(...) ((void)0)
#include "../userland/src/init.c"
#undef main
#undef printf

static int modified_root, mount_kind, made, exec_calls;
static char executed[128];
static int
mock_stat(const char *path, struct stat *st)
{
    if (strcmp(path, "/sbin/launchd.darwin") == 0) {
        return modified_root ? 0 : -1;
    }
    if (strcmp(path, "/test-mount") == 0) {
        if (mount_kind == 0) return -1;
        st->st_mode = mount_kind == 1 ? S_IFDIR : S_IFREG;
        return 0;
    }
    return -1;
}
static int
mock_execve(const char *path, char *const argv[], char *const envp[])
{
    (void)envp;
    if (strcmp(path, argv[0]) != 0) return -1;
    strcpy(executed, path);
    exec_calls++;
    return -1;
}
int
sysctlbyname(const char *name, void *oldp, size_t *oldlen, const void *newp, size_t len)
{
    (void)oldp; (void)oldlen;
    if (strcmp(name, "kern.apfs_synthetic") || len != 11 || memcmp(newp, "/test-mount", 11)) return -1;
    made++;
    return 0;
}
static int
exec_case(int flash, int renamed, const char *request, const char *want)
{
    char line[160] = "exec ";
    strcpy(line + 5, request);
    flash_root_mode = flash;
    modified_root = renamed;
    executed[0] = 0;
    exec_calls = 0;
    run_command(line);
    return exec_calls == 1 && strcmp(executed, want) == 0;
}
int
main(int argc, char **argv, char **envp)
{
    (void)argc; (void)argv; (void)envp;
    if (!exec_case(1, 0, "/sbin/launchd.darwin", "/sbin/launchd")) return 1;
    if (!exec_case(1, 1, "/sbin/launchd.darwin", "/sbin/launchd.darwin")) return 2;
    if (!exec_case(0, 0, "/sbin/launchd.darwin", "/sbin/launchd.darwin")) return 3;
    if (!exec_case(1, 0, "/another-program", "/another-program")) return 4;
    mount_kind = 1; made = 0;
    if (!mount_dir("/test-mount") || made) return 5;
    mount_kind = 0; made = 0;
    if (!mount_dir("/test-mount") || made != 1) return 6;
    mount_kind = 2; made = 0;
    if (mount_dir("/test-mount") || made) return 7;
    printf("PASS: four launch handoff cases and three mount-point cases; all system-changing calls mocked\n");
    return 0;
}
