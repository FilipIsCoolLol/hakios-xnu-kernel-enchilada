#include <assert.h>
#include "../userland/src/hid_motion_feed.h"

int
main(void)
{
	struct motion_feed feed = { 0 };
	unsigned sent = 0;

	assert(motion_pending(&feed, 100) == 1);
	feed.started = true;
	feed.seen = 100;
	assert(motion_pending(&feed, 100) == 0);
	assert(motion_pending(&feed, 105) == 5);
	assert(motion_pending(&feed, 200) == MOTION_RING_SIZE);
	feed.seen = UINT32_MAX - 1;
	assert(motion_pending(&feed, 1) == 3);

	for (uint64_t time = 1000000; time <= 1300000; time += 20000) {
		sent += motion_feed_take(&feed, time, 30000, 20000);
	}
	assert(sent == 11);
	assert(!motion_feed_take(&feed, 1300000, -1, 20000));
	assert(!motion_feed_take(&feed, 1320000, 0, 20000));
	assert(motion_feed_take(&feed, 1340000, 5000, 20000));
	assert(motion_feed_take(&feed, 1360000, 5000, 20000));
}
