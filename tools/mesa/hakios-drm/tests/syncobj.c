/* gcc -std=gnu11 -I tests -I ../../../xnu-deps/build/mesa/mesa-25.0.7/include -pthread tests/syncobj.c -o /tmp/opencode/syncobj-test && /tmp/opencode/syncobj-test
 * Run from tools/mesa/hakios-drm. */
#include <assert.h>
#include "../hakios.drm.c"

static uint32_t completed;
static unsigned polls, waits;
static bool complete_on_wait;
kern_return_t
IOConnectCallStructMethod(io_connect_t connection, unsigned selector, const void *input,
    size_t input_size, void *output, size_t *output_size)
{
	const struct drm_msm_wait_fence *wait = input;
	(void)connection;
	(void)input_size;
	(void)output;
	(void)output_size;
	if (selector == DRM_COMMAND_BASE + DRM_MSM_GEM_SUBMIT) {
		struct drm_msm_gem_submit *submit = output;
		assert(*output_size == sizeof(*submit));
		submit->fence = 22;
		return 0;
	}
	assert(selector == DRM_COMMAND_BASE + DRM_MSM_WAIT_FENCE);
	assert(wait->fence != 0);
	if (wait->timeout.tv_sec || wait->timeout.tv_nsec) {
		waits++;
		if (complete_on_wait) completed = wait->fence;
	} else {
		polls++;
	}
	return wait->fence <= completed ? 0 : kIOReturnTimeout;
}

int
main(void)
{
	struct syncobj s = { .pending = PENDING };
	for (unsigned i = 0; i < PENDING; i++) {
		s.on_the_way[i].point = i + 1;
		s.on_the_way[i].fence = i + 1;
	}
	assert(!syncobj_add(&s, 17, 17));
	assert(s.pending == PENDING && s.reached == 0 && s.on_the_way[0].fence == 1);
	completed = 1;
	assert(syncobj_add(&s, 17, 17));
	assert(s.pending == PENDING && s.reached == 1 && s.on_the_way[0].fence == 2);
	completed = 17;
	uint32_t done = 0;
	syncobj_poll(&s, &done);
	assert(s.pending == 0 && s.reached == 17);

	uint32_t handles[2];
	uint64_t points[2] = { 1, 1 };
	assert(drmSyncobjCreate(0, 0, &handles[0]) == 0);
	assert(drmSyncobjCreate(0, 0, &handles[1]) == 0);
	completed = 0;
	struct drm_msm_gem_submit_syncobj signal = { .handle = handles[1] };
	struct drm_msm_gem_submit empty = { .flags = MSM_SUBMIT_SYNCOBJ_OUT,
	    .nr_out_syncobjs = 1, .out_syncobjs = (uintptr_t)&signal };
	polls = waits = 0;
	assert(submit_with_syncobjs(&empty, sizeof(empty)) == 0);
	assert(drmSyncobjWait(0, &handles[1], 1, 0, 0, NULL) == 0);
	assert(polls == 0 && waits == 0);
	assert(drmSyncobjReset(0, &handles[1], 1) == 0);
	assert(syncobj_add(syncobj_of(handles[0]), 1, 1));
	errno = EIO;
	assert(drmSyncobjTimelineWait(0, handles, points, 1, 0, 0, NULL) == -ETIME);
	assert(errno == ETIME); /* Mesa distinguishes VK_TIMEOUT using errno. */
	polls = waits = 0;
	assert(drmSyncobjTimelineWait(0, handles, points, 1, 0,
	    DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE, NULL) == 0);
	assert(polls == 0 && waits == 0);
	assert(syncobj_of(handles[0])->reached == 0); /* available does not mean completed */
	assert(syncobj_of(handles[0])->pending == 1);
	uint64_t future = 2;
	errno = EIO;
	assert(drmSyncobjTimelineWait(0, handles, &future, 1, 0,
	    DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE | DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, NULL) == -ETIME);
	assert(errno == ETIME && polls == 0 && waits == 0);
	errno = EIO;
	assert(drmSyncobjWait(0, handles, 1, 0, 0, NULL) == -ETIME && errno == ETIME);

	/* Submission on the single ring must not wait on the CPU for prior GPU work. */
	struct drm_msm_gem_submit_syncobj dependency = { .handle = handles[0], .point = 1 };
	struct drm_msm_gem_submit sub = { .flags = MSM_SUBMIT_SYNCOBJ_IN, .nr_cmds = 1,
	    .nr_in_syncobjs = 1, .in_syncobjs = (uintptr_t)&dependency,
	    .syncobj_stride = sizeof(dependency) };
	polls = waits = 0;
	assert(submit_with_syncobjs(&sub, sizeof(sub)) == 0);
	assert(sub.fence == 22 && polls == 0 && waits == 0 && completed == 0);
	assert(syncobj_of(handles[0])->reached == 0 && syncobj_of(handles[0])->pending == 1);

	/* An already satisfied timeline must not cause an extra blocking GPU wait. */
	syncobj_of(handles[0])->reached = 1;
	syncobj_of(handles[0])->on_the_way[0].point = 2;
	assert(syncobj_add(syncobj_of(handles[1]), 1, 2));
	complete_on_wait = true;
	polls = waits = 0;
	assert(drmSyncobjTimelineWait(0, handles, points, 2, now_ns() + 1000000000,
	    DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL) == 0);
	assert(waits == 1 && completed == 2);
	assert(polls == 1); /* The successful blocking wait already established completion. */
	assert(drmSyncobjDestroy(0, handles[0]) == 0);
	assert(drmSyncobjDestroy(0, handles[1]) == 0);
	errno = 0;
	assert(drmSyncobjTimelineWait(0, handles, points, 1, 0, 0, NULL) == -EINVAL);
	assert(errno == EINVAL);
	puts("PASS: syncobj timeout, availability, completion and pending-queue handling");
	return 0;
}
