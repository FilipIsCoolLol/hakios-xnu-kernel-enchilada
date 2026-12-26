/* Compile experiment only: namespace API bridge from XNU 8796 to 12377.
 * This code has not been validated on an HFS+ volume and must not be used
 * to boot a phone or mount a volume for writing.
 */
#ifndef ENCHILADA_HFS_12377_COMPAT_H
#define ENCHILADA_HFS_12377_COMPAT_H
#include <sys/types.h>
#include <sys/errno.h>
#include <sys/vnode.h>
#include <sys/fsctl.h>

/* Kernel-private declarations, deliberately not exposed by the KPI headers. */
extern int vfs_materialize_file(struct vnode *, uint64_t, int64_t, int64_t);
extern int vfs_materialize_dir(struct vnode *, uint64_t, char *, size_t);

static inline int
enchilada_hfs_materialize(struct vnode *vp, uint64_t op)
{
    op &= ~NAMESPACE_HANDLER_NSPACE_EVENT;
    if (vnode_isreg(vp))
        return vfs_materialize_file(vp, op, -1, -1);
    if (vnode_isdir(vp))
        return vfs_materialize_dir(vp, op, NULL, 0);
    return ENOTSUP;
}

/* In the 8796 source this callback always returned success without action.
 * XNU 12377 says snapshot namespace events are no longer supported. */
static inline int
enchilada_hfs_snapshot_event(vnode_t vp, time_t ctime, uint64_t op, void *arg)
{
    (void)vp; (void)ctime; (void)op; (void)arg;
    return 0;
}
#define resolve_nspace_item enchilada_hfs_materialize
#define nspace_snapshot_event enchilada_hfs_snapshot_event
#endif
