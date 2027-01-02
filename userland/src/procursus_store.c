/* Procursus on ramfs, committed to an existing HFS+ data volume.
 * No raw block I/O: this deliberately does not use var_store's partition archive.
 * Archive API headers: libarchive v3.3.3 (BSD license, see include/libarchive).
 */
#include "../include/libarchive/archive.h"
#include "../include/libarchive/archive_entry.h"
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#define HASH_CTX CC_SHA256_CTX
#define hash_init CC_SHA256_Init
#define hash_update CC_SHA256_Update
#define hash_final CC_SHA256_Final
#else
#include <openssl/sha.h>
#define HASH_CTX SHA256_CTX
#define hash_init SHA256_Init
#define hash_update SHA256_Update
#define hash_final SHA256_Final
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fts.h>
#include <inttypes.h>
#include <locale.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LIVE "/private/preboot/jb-rw/procursus"
#define STORE "/private/var/hakios"
#define READY "/private/var/run/hakios-procursus.ready"
#define INITIALIZED "/private/var/run/hakios-procursus.initialized"
#define RECOVERY "/private/var/run/hakios-procursus.recovery"
#define REQUEST "/private/var/run/hakios-procursus.request"
#define SAVE_INTERVAL_SECONDS 60
#define DATA_SYNC_INTERVAL_SECONDS 15
struct header {
    char magic[8];
    uint64_t bytes;
    unsigned char digest[32];
    uint64_t version, reserved;
};
_Static_assert(sizeof(struct header) == 64, "snapshot header ABI");
static const char *live = LIVE, *store = STORE, *ready = READY, *initialized = INITIALIZED,
                  *request = REQUEST, *recovery = RECOVERY;
static int test_mode;
static int diagnostic_fd = -1;
static void note(const char *fmt, ...) {
    char message[2048], line[2200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);
    int n = snprintf(line, sizeof(line), "procursus_store[%ld] %lld: %s\n", (long)getpid(),
                     (long long)time(NULL), message);
    size_t count = n > 0 && (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
    (void)write(STDERR_FILENO, line, count);
    if (diagnostic_fd >= 0)
        (void)write(diagnostic_fd, line, count);
}
static int path(char *out, size_t cap, const char *a, const char *b) {
    int n = snprintf(out, cap, "%s/%s", a, b);
    return n >= 0 && (size_t)n < cap;
}
static int durable_dir(const char *p) {
    int fd = open(p, O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return 0;
    int rc = fsync(fd), e = errno;
    close(fd);
    /* HFS implementations can lack directory fsync. sync still flushes their dirty metadata. */
    if (rc && (e == EINVAL || e == ENOTSUP)) {
        note("directory fsync unsupported for %s; flushing filesystem", p);
        sync();
        return 1;
    }
    if (rc)
        note("fsync directory %s: %s", p, strerror(e));
    return rc == 0;
}
static int storage_ok(void) {
#ifdef __APPLE__
    struct statfs fs;
    if (statfs("/private/var", &fs) || strcmp(fs.f_fstypename, "hfs")) {
        note("refusing persistence: /private/var is not the existing HFS+ data mount");
        return 0;
    }
#endif
    struct stat s;
    if (mkdir(store, 0700) && errno != EEXIST)
        return 0;
    if (lstat(store, &s) || !S_ISDIR(s.st_mode) || (!test_mode && (s.st_uid != 0 || (s.st_mode & 0022)))) {
        note("unsafe storage directory %s", store);
        return 0;
    }
    char logpath[4096];
    if (diagnostic_fd < 0 && path(logpath, sizeof logpath, store, "procursus.log")) {
        diagnostic_fd = open(logpath, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0600);
        if (diagnostic_fd >= 0)
            (void)fchmod(diagnostic_fd, 0600);
    }
    return 1;
}
static int lock_file(const char *p) {
    int fd = open(p, O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    struct flock f = {0};
    if (fd < 0)
        return -1;
    f.l_type = F_WRLCK;
    f.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &f)) {
        close(fd);
        return -1;
    }
    return fd;
}
static int safe_name(const char *s) {
    if (!s || !*s || s[0] == '/')
        return 0;
    for (const char *p = s; *p;) {
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == 2 && p[0] == '.' && p[1] == '.')
            return 0;
        if (!e)
            break;
        p = e + 1;
    }
    return 1;
}
static int hash_file(int fd, off_t offset, uint64_t size, unsigned char out[32]) {
    unsigned char buf[65536];
    HASH_CTX ctx;
    hash_init(&ctx);
    while (size) {
        size_t want = size > sizeof buf ? sizeof buf : (size_t)size;
        ssize_t n = pread(fd, buf, want, offset);
        if (n <= 0)
            return 0;
        hash_update(&ctx, buf, (unsigned)n);
        offset += n;
        size -= (uint64_t)n;
    }
    hash_final(out, &ctx);
    return 1;
}
static int valid_snapshot(const char *p, int *outfd) {
    struct header h;
    struct stat st;
    unsigned char digest[32];
    int fd = open(p, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    int ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > (off_t)sizeof h &&
             pread(fd, &h, sizeof h, 0) == sizeof h && !memcmp(h.magic, "HKPROC1", 8) && h.version == 1 &&
             h.bytes > 0 && h.bytes == (uint64_t)st.st_size - sizeof h &&
             hash_file(fd, sizeof h, h.bytes, digest) && !memcmp(digest, h.digest, 32);
    if (!ok) {
        note("snapshot %s rejected (header, length or SHA-256)", p);
        close(fd);
        return 0;
    }
    if (outfd)
        *outfd = fd;
    else
        close(fd);
    return 1;
}
static int archive_error(struct archive *a, const char *step, int rc) {
    if (rc >= ARCHIVE_OK)
        return 1;
    note("%s: %s (status %d, archive errno %d)", step, archive_error_string(a), rc, archive_errno(a));
    return 0;
}
static int pack(int fd) {
    struct archive *disk = archive_read_disk_new(), *out = archive_write_new();
    struct archive_entry_linkresolver *resolver = archive_entry_linkresolver_new();
    struct archive_entry *entry = NULL, *copy = NULL, *spare = NULL;
    uint64_t count = 0;
    int ok = 0, rc;
    if (!disk || !out || !resolver)
        goto done;
    archive_read_disk_set_symlink_physical(disk);
    archive_entry_linkresolver_set_strategy(resolver, ARCHIVE_FORMAT_TAR_PAX_RESTRICTED);
    if (!archive_error(out, "pax format", archive_write_set_format_pax_restricted(out)) ||
        !archive_error(out, "open archive", archive_write_open_fd(out, fd)) ||
        !archive_error(disk, "open live prefix", archive_read_disk_open(disk, live)))
        goto done;
    entry = archive_entry_new();
    if (!entry)
        goto done;
    while ((rc = archive_read_next_header2(disk, entry)) != ARCHIVE_EOF) {
        if (!archive_error(disk, "read prefix entry", rc))
            goto done;
        const char *source = archive_entry_pathname(entry);
        size_t base = strlen(live);
        if (strncmp(source, live, base) || (source[base] && source[base] != '/'))
            goto done;
        const char *rel = source[base] ? source + base + 1 : ".";
        if (!safe_name(rel))
            goto done;
        if (archive_read_disk_can_descend(disk) &&
            !archive_error(disk, "descend", archive_read_disk_descend(disk)))
            goto done;
        if (archive_entry_filetype(entry) == AE_IFSOCK) {
            note("transient socket omitted: %s", rel);
            continue;
        }
        copy = archive_entry_clone(entry);
        if (!copy)
            goto done;
        archive_entry_set_pathname(copy, rel);
        archive_entry_linkify(resolver, &copy, &spare);
        if (!copy || spare) {
            note("unexpected deferred hard-link entry");
            goto done;
        }
        if (!archive_error(out, "write archive header", archive_write_header(out, copy)))
            goto done;
        if (archive_entry_filetype(copy) == AE_IFREG && !archive_entry_hardlink(copy)) {
            char buffer[65536];
            ssize_t n;
            uint64_t total = 0;
            while ((n = archive_read_data(disk, buffer, sizeof buffer)) > 0) {
                size_t off = 0;
                while (off < (size_t)n) {
                    ssize_t w = archive_write_data(out, buffer + off, (size_t)n - off);
                    if (w <= 0)
                        goto done;
                    off += (size_t)w;
                }
                total += (uint64_t)n;
            }
            if (n < 0 || total != (uint64_t)archive_entry_size(copy)) {
                note("file changed or could not be read: %s", rel);
                goto done;
            }
        }
        if (!archive_error(out, "finish archive entry", archive_write_finish_entry(out)))
            goto done;
        archive_entry_free(copy);
        copy = NULL;
        count++;
    }
    ok = archive_error(out, "finish snapshot", archive_write_close(out));
    note("packed %" PRIu64 " entries, including ownership, modes, links and filesystem-provided attributes",
         count);
done:
    archive_entry_free(entry);
    archive_entry_free(copy);
    archive_entry_free(spare);
    if (resolver)
        archive_entry_linkresolver_free(resolver);
    if (disk)
        archive_read_free(disk);
    if (out)
        archive_write_free(out);
    return ok;
}
static int unpack(int fd, const char *destination) {
    struct archive *in = archive_read_new(), *out = archive_write_disk_new();
    struct archive_entry *entry = NULL;
    char cwd[4096];
    char name[4096] = "(before first entry)";
    int ok = 0, rc;
    uint64_t count = 0;
    if (!getcwd(cwd, sizeof cwd) || !in || !out)
        return 0;
    archive_read_support_format_tar(in);
    archive_read_support_filter_none(in);
    /* The destination is ramfs, not HFS+. Apple libarchive can otherwise
     * attempt resource-fork compression and fail in its decompression fallback. */
    archive_write_disk_set_options(
        out, ARCHIVE_EXTRACT_OWNER | ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_ACL |
                 ARCHIVE_EXTRACT_FFLAGS | ARCHIVE_EXTRACT_XATTR | ARCHIVE_EXTRACT_SECURE_SYMLINKS |
                 ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS |
                 ARCHIVE_EXTRACT_NO_HFS_COMPRESSION);
    if (chdir(destination) || lseek(fd, sizeof(struct header), SEEK_SET) < 0 ||
        !archive_error(in, "open snapshot payload", archive_read_open_fd(in, fd, 65536)))
        goto done;
    while ((rc = archive_read_next_header(in, &entry)) != ARCHIVE_EOF) {
        snprintf(name, sizeof name, "%s", entry && archive_entry_pathname(entry) ? archive_entry_pathname(entry) : "(unknown)");
        if (!archive_error(in, "read snapshot entry", rc) || !safe_name(archive_entry_pathname(entry)) ||
            (archive_entry_hardlink(entry) && !safe_name(archive_entry_hardlink(entry))))
            goto done;
        if (!archive_error(out, "restore header/metadata", archive_write_header(out, entry)))
            goto done;
        const void *buf;
        size_t bytes;
        la_int64_t offset;
        while ((rc = archive_read_data_block(in, &buf, &bytes, &offset)) == ARCHIVE_OK)
            if (!archive_error(out, "restore file data", archive_write_data_block(out, buf, bytes, offset)))
                goto done;
        if (rc != ARCHIVE_EOF) {
            archive_error(in, "read snapshot data", rc);
            goto done;
        }
        if (!archive_error(out, "restore final metadata", archive_write_finish_entry(out)))
            goto done;
        count++;
    }
    ok = archive_error(out, "close restored tree", archive_write_close(out));
    note("restored %" PRIu64 " entries to staging tree %s", count, destination);
done:
    if (!ok)
        note("failed extraction entry %s in %s", name, destination);
    /* Free the disk writer (including deferred metadata) inside staging. */
    archive_write_free(out);
    archive_read_free(in);
    if (chdir(cwd))
        ok = 0;
    return ok;
}
static int prefix_valid(const char *root) {
    char p[4096];
    struct stat st;
    const char *required[] = {"Library/dpkg/status", "etc/master.passwd", "usr/bin/dpkg", "prep.sh"};
    for (unsigned i = 0; i < sizeof required / sizeof *required; i++) {
        if (!path(p, sizeof p, root, required[i]) || stat(p, &st) || !S_ISREG(st.st_mode)) {
            note("incomplete prefix: %s", required[i]);
            return 0;
        }
    }
    return 1;
}
/* Only files created by interrupted snapshot commits, while holding the saver lock. */
static void clean_pending(void) {
    DIR *dir = opendir(store);
    struct dirent *entry;
    char file[4096];
    struct stat st;
    if (!dir)
        return;
    while ((entry = readdir(dir))) {
        if (strncmp(entry->d_name, "pending.", 8) && strncmp(entry->d_name, "previous.", 9))
            continue;
        if (path(file, sizeof file, store, entry->d_name) && lstat(file, &st) == 0 && S_ISREG(st.st_mode)) {
            if (unlink(file) == 0)
                note("removed interrupted snapshot staging file %s", file);
        }
    }
    closedir(dir);
}
static int touch(const char *p);
/* Staging is private to boot init. Never follow symlinks into the seed or outside. */
static int discard_stage(const char *p) {
    struct stat st;
    if (lstat(p, &st))
        return errno == ENOENT;
    if (!S_ISDIR(st.st_mode))
        return unlink(p) == 0;
    if (chmod(p, 0700))
        return 0;
    DIR *d = opendir(p);
    if (!d)
        return 0;
    struct dirent *e;
    int ok = 1;
    char child[4096];
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        if (!path(child, sizeof child, p, e->d_name) || !discard_stage(child)) {
            ok = 0;
            break;
        }
    }
    closedir(d);
    return ok && rmdir(p) == 0;
}
static int recovery_guard(void) {
    if (!touch(recovery)) {
        note("cannot protect snapshots for recovery boot: %s", strerror(errno));
        return 0;
    }
    note("RECOVERY: automatic and manual snapshot saves disabled for this boot; both committed archives retained");
    return 1;
}
static int restore_locked(void) {
    struct stat existing;
    if ((!test_mode && getppid() != 1) || access(ready, F_OK) == 0 || lstat(live, &existing) == 0) {
        note("refusing restore: bootstrap already exists, userspace is ready, or caller is not boot init");
        return 1;
    }
    const char *names[] = {"procursus.current", "procursus.previous"};
    char p[4096], stage[4096];
    int damaged = 0;
    for (unsigned i = 0; i < 2; i++) {
        int fd = -1;
        if (!path(p, sizeof p, store, names[i]))
            return 1;
        if (!valid_snapshot(p, &fd)) {
            if (lstat(p, &existing) == 0 || errno != ENOENT)
                damaged = 1;
            continue;
        }
        note("restoring verified %s", p);
        int n = snprintf(stage, sizeof stage, "%s.restore.%ld.%u", live, (long)getpid(), i);
        if (n < 0 || (size_t)n >= sizeof stage || mkdir(stage, 0700)) {
            close(fd);
            return 1;
        }
        int ok = unpack(fd, stage) && prefix_valid(stage);
        close(fd);
        /* Do not rotate a failed current into the previous slot on a later save. */
        if (ok && (damaged || i != 0) && !recovery_guard())
            ok = 0;
        if (ok && rename(stage, live) == 0) {
            note("restore committed at %s before userspace startup", live);
            return 0;
        }
        damaged = 1;
        note("restore FAILED for %s; no partially initialized prefix published; trying remaining snapshot", p);
        if (!discard_stage(stage))
            note("could not fully discard staging tree %s: %s", stage, strerror(errno));
    }
    if (damaged) {
        if (!recovery_guard())
            return 1;
        note("RECOVERY: neither snapshot restored; original bootstrap may be populated without replacing saved archives");
    } else {
        note("no valid snapshot; original bootstrap may be populated");
    }
    return 2;
}
static int restore(void) {
    char file[4096];
    if (!path(file, sizeof file, store, "procursus.lock"))
        return 1;
    int guard = lock_file(file);
    if (guard < 0) {
        note("restore refused: another snapshot operation owns the storage");
        return 1;
    }
    clean_pending();
    int result = restore_locked();
    close(guard);
    return result;
}
static int touch(const char *p) {
    int fd = open(p, O_WRONLY | O_CREAT | O_NOFOLLOW, 0600);
    if (fd < 0)
        return 0;
    close(fd);
    return 1;
}
static int prepare(void) {
    if (!prefix_valid(live))
        return 1;
    const char *files[] = {"etc/apt/apt.conf.d/99hakios-procursus", "etc/dpkg/dpkg.cfg.d/99hakios-procursus",
                          "etc/apt/apt.conf.d/99hakios-rootless-space"};
    const char *text[] = {"DPkg::Post-Invoke { \"/redwood/bin/procursus_store request || true\"; };\n",
                          "post-invoke=/redwood/bin/procursus_store request || true\n",
                          "Dir::Usr \"/var/jb/usr\";\n"};
    for (unsigned i = 0; i < sizeof files / sizeof files[0]; i++) {
        char p[4096];
        if (!path(p, sizeof p, live, files[i]))
            return 1;
        int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (fd < 0) {
            note("write package manager configuration %s: %s", p, strerror(errno));
            return 1;
        }
        int ok = write(fd, text[i], strlen(text[i])) == (ssize_t)strlen(text[i]);
        close(fd);
        if (!ok)
            return 1;
    }
    if (!touch(ready))
        return 1;
    note("prefix ready; transaction hooks installed; waiting for bootstrap registration");
    return 0;
}
static int packages_consistent(unsigned char hash[32]) {
    char p[4096];
    path(p, sizeof p, live, "Library/dpkg/updates");
    DIR *dir = opendir(p);
    struct dirent *d;
    if (dir) {
        while ((d = readdir(dir)))
            if (d->d_name[0] >= '0' && d->d_name[0] <= '9') {
                closedir(dir);
                note("dpkg journal still has pending updates");
                return 0;
            }
        closedir(dir);
    }
    path(p, sizeof p, live, "Library/dpkg/status");
    FILE *f = fopen(p, "r");
    char *line = NULL;
    size_t cap = 0;
    int ok = f != NULL;
    unsigned packages = 0, states = 0;
    if (!f)
        return 0;
    while (getline(&line, &cap, f) > 0) {
        if (!strncmp(line, "Package:", 8))
            packages++;
        if (!strncmp(line, "Status:", 7))
            states++;
        if (!strncmp(line, "Status:", 7) &&
            (strstr(line, "reinstreq") || strstr(line, "half-") || strstr(line, "unpacked") ||
             strstr(line, "triggers-pending") || strstr(line, "triggers-awaited")))
            ok = 0;
    }
    if (!packages || packages != states)
        ok = 0;
    free(line);
    if (ferror(f))
        ok = 0;
    struct stat st;
    if (fstat(fileno(f), &st) || !hash_file(fileno(f), 0, (uint64_t)st.st_size, hash))
        ok = 0;
    fclose(f);
    if (!ok)
        note("package database not in a completed transaction state; save deferred");
    return ok;
}
struct tree_stamp {
    unsigned char digest[32];
    int valid;
};

static int entry_order(const FTSENT **a, const FTSENT **b) {
    return strcmp((*a)->fts_name, (*b)->fts_name);
}

static int tree_stamp(unsigned char digest[32]) {
    char *roots[] = {(char *)live, NULL};
    FTS *tree = fts_open(roots, FTS_PHYSICAL | FTS_NOCHDIR, entry_order);
    if (!tree)
        return 0;
    HASH_CTX hash;
    hash_init(&hash);
    int ok = 0;
    for (;;) {
        errno = 0;
        FTSENT *entry = fts_read(tree);
        if (!entry) {
            ok = errno == 0;
            break;
        }
        if (entry->fts_info == FTS_DP)
            continue;
        if (entry->fts_info == FTS_ERR || entry->fts_info == FTS_DNR ||
            entry->fts_info == FTS_NS || entry->fts_info == FTS_DC || !entry->fts_statp)
            break;
        const struct stat *st = entry->fts_statp;
        if (S_ISSOCK(st->st_mode))
            continue;
#ifdef __APPLE__
        const struct timespec modified = st->st_mtimespec, changed = st->st_ctimespec;
#else
        const struct timespec modified = st->st_mtim, changed = st->st_ctim;
#endif
        /* ctime catches permission, link and xattr changes. Reading files must not dirty the stamp. */
        const uint64_t fields[] = {st->st_dev, st->st_ino, st->st_mode, st->st_nlink, st->st_uid,
                                   st->st_gid, st->st_size, modified.tv_sec, modified.tv_nsec,
                                   changed.tv_sec, changed.tv_nsec};
        hash_update(&hash, entry->fts_path, (unsigned)entry->fts_pathlen + 1);
        hash_update(&hash, fields, sizeof fields);
    }
    fts_close(tree);
    if (ok)
        hash_final(digest, &hash);
    return ok;
}

static int save(unsigned char status_hash[32], struct tree_stamp *last, int periodic) {
    char p[4096], tmp[4096], current[4096], previous[4096], prevtmp[4096];
    int locks[5], held = 0, fd = -1, ok = 0;
    if (access(recovery, F_OK) == 0) {
        note("save refused: recovery boot; committed snapshots protected");
        return 0;
    }
    if (access(ready, F_OK) || access(initialized, F_OK) || !prefix_valid(live)) {
        note("save deferred: bootstrap initialization has not completed");
        return 0;
    }
    path(p, sizeof p, store, "procursus.lock");
    locks[held] = lock_file(p);
    if (locks[held] < 0)
        return 0;
    held++;
    clean_pending();
    const char *pkglocks[] = {"Library/dpkg/lock-frontend", "Library/dpkg/lock", "var/lib/apt/lists/lock",
                              "var/cache/apt/archives/lock"};
    for (unsigned i = 0; i < 4; i++) {
        path(p, sizeof p, live, pkglocks[i]);
        locks[held] = lock_file(p);
        if (locks[held] < 0) {
            note("save deferred: active package transaction (%s)", pkglocks[i]);
            goto done;
        }
        held++;
    }
    if (!packages_consistent(status_hash))
        goto done;
    path(current, sizeof current, store, "procursus.current");
    struct tree_stamp snapshot = {0};
    if (last)
        snapshot.valid = tree_stamp(snapshot.digest);
    if (periodic && snapshot.valid && last->valid &&
        !memcmp(snapshot.digest, last->digest, sizeof snapshot.digest) && !access(current, F_OK)) {
        ok = 1;
        goto done;
    }
    if (periodic)
        note("save trigger: periodic Procursus changes");
    path(previous, sizeof previous, store, "procursus.previous");
    snprintf(tmp, sizeof tmp, "%s/pending.%ld", store, (long)getpid());
    snprintf(prevtmp, sizeof prevtmp, "%s/previous.%ld", store, (long)getpid());
    fd = open(tmp, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        goto done;
    struct header h = {0};
    if (write(fd, &h, sizeof h) != sizeof h || !pack(fd))
        goto done;
    off_t end = lseek(fd, 0, SEEK_END);
    if (end <= (off_t)sizeof h)
        goto done;
    memcpy(h.magic, "HKPROC1", 8);
    h.version = 1;
    h.bytes = (uint64_t)end - sizeof h;
    if (!hash_file(fd, sizeof h, h.bytes, h.digest) || pwrite(fd, &h, sizeof h, 0) != sizeof h || fsync(fd))
        goto done;
    if (!valid_snapshot(tmp, NULL))
        goto done;
#ifdef PROC_STORE_TEST
    if (getenv("HAKIOS_PROC_FAIL_COMMIT")) {
        note("test: interrupted before atomic replacement");
        goto done;
    }
#endif
    if (valid_snapshot(current, NULL)) {
        if (link(current, prevtmp) || rename(prevtmp, previous) || !durable_dir(store))
            goto done;
    }
    if (rename(tmp, current) || !durable_dir(store))
        goto done;
    unlink(request);
    if (last)
        *last = snapshot;
    ok = 1;
    note("save COMMITTED: %" PRIu64 " bytes, SHA-256 verified; previous valid snapshot retained", h.bytes);
done:
    if (fd >= 0) {
        close(fd);
        unlink(tmp);
        unlink(prevtmp);
    }
    while (held)
        close(locks[--held]);
    if (!ok)
        note("save not committed; existing snapshots retained");
    return ok;
}
#ifdef __APPLE__
static int state(int *value, int write_state) {
    size_t n = sizeof *value;
    return sysctlbyname("kern.hakios.var_save", write_state ? NULL : value, write_state ? NULL : &n,
                        write_state ? value : NULL, write_state ? sizeof *value : 0);
}
#endif
static int flush_data_volume(void) {
    if (test_mode)
        return 1;
#ifdef __APPLE__
    static int reported, warned;
    if (sync_volume_np("/private/var", SYNC_VOLUME_WAIT | SYNC_VOLUME_FULLSYNC) == 0) {
        if (!reported) {
            note("HFS+ data volume full sync completed");
            reported = 1;
        }
        return 1;
    }
    if (!warned) {
        note("HFS+ full sync failed (%s); requesting filesystem writeback", strerror(errno));
        warned = 1;
    }
#endif
    sync();
    return 0;
}

static time_t monotonic_seconds(void) {
    struct timespec now = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static int watch(void) {
    unsigned char saved[32] = {0}, now[32];
    struct tree_stamp last = {0};
    int last_ready = 0;
    int interval = test_mode ? 4 : SAVE_INTERVAL_SECONDS;
    time_t next_save = monotonic_seconds() + interval;
    time_t next_sync = monotonic_seconds() + DATA_SYNC_INTERVAL_SECONDS;
#ifdef __APPLE__
    int register_state = 1;
    int registered = state(&register_state, 1) == 0;
    if (!registered)
        note("could not register save handshake at startup (%s); checking for an outstanding request", strerror(errno));
#endif
    note("watching package transactions, %d-second snapshots and %d-second HFS+ sync", interval, DATA_SYNC_INTERVAL_SECONDS);
    for (;;) {
        int asked = 0;
#ifdef __APPLE__
        int s = 0;
        if (!state(&s, 0)) {
            /* The previous watcher may have died after the kernel requested a save. */
            asked = s == 2;
            if (!registered && s == 0)
                registered = state(&register_state, 1) == 0;
        }
#endif
        time_t seconds = monotonic_seconds();
        int due = seconds >= next_save;
        if (due)
            next_save = seconds + interval;
        if (seconds >= next_sync || asked) {
            flush_data_volume();
            next_sync = seconds + DATA_SYNC_INTERVAL_SECONDS;
        }
        int snapshot_done = 0;
        if (access(recovery, F_OK) != 0 && !access(ready, F_OK) && !access(initialized, F_OK)) {
            int changed = packages_consistent(now) && memcmp(saved, now, 32);
            int immediate = asked || changed || access(request, F_OK) == 0 || !last_ready;
            if (immediate || due) {
                if (immediate)
                    note("save trigger: %s", asked ? "controlled kernel return"
                                             : changed ? "completed package database changed"
                                                       : "queued package transaction or bootstrap initialization");
                unsigned char committed[32];
                if (save(committed, asked ? NULL : &last, !immediate)) {
                    snapshot_done = 1;
                    memcpy(saved, committed, 32);
                    last_ready = 1;
                }
            }
        }
        if (asked && snapshot_done && flush_data_volume()) {
#ifdef __APPLE__
            int done = 3;
            if (state(&done, 1) != 0) {
                note("snapshot synced but could not acknowledge controlled return: %s", strerror(errno));
                sleep(2);
                continue;
            }
#endif
            note("controlled return: snapshot committed and HFS+ synchronized");
            return 0;
        }
        sleep(2);
    }
}
int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    setvbuf(stderr, NULL, _IONBF, 0);
#ifdef PROC_STORE_TEST
    const char *base = getenv("HAKIOS_PROC_TEST_BASE");
    static char a[4096], b[4096], c[4096], d[4096], e[4096], f[4096];
    if (base) {
        test_mode = 1;
        path(a, sizeof a, base, "live");
        live = a;
        path(b, sizeof b, base, "store");
        store = b;
        path(c, sizeof c, base, "ready");
        ready = c;
        path(d, sizeof d, base, "initialized");
        initialized = d;
        path(e, sizeof e, base, "request");
        request = e;
        path(f, sizeof f, base, "recovery");
        recovery = f;
    }
#endif
    if (argc != 2) {
        note("usage: procursus_store restore|prepare|request|initialized|save|watch");
        return 1;
    }
    if (!strcmp(argv[1], "request"))
        return touch(request) ? 0 : 1;
    if (!strcmp(argv[1], "watch") && access(ready, F_OK) != 0) {
        note("no initialized persistent prefix to watch");
        return 0;
    }
    if (!storage_ok())
        return 1;
    if (!strcmp(argv[1], "restore"))
        return restore();
    if (!strcmp(argv[1], "prepare"))
        return prepare();
    if (!strcmp(argv[1], "initialized"))
        return touch(initialized) && touch(request) ? 0 : 1;
    if (!strcmp(argv[1], "save")) {
        unsigned char hash[32];
        return save(hash, NULL, 0) && flush_data_volume() ? 0 : 1;
    }
    if (!strcmp(argv[1], "watch"))
        return watch();
    return 1;
}
