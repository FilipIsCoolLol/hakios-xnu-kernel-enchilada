#!/usr/bin/env python3
"""Host-only tests of the exact stage 17 diagnostic bookkeeping helpers.

No phone, hardware access, kernel build, or firmware required.
"""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'drivers/audio/hakios.adsp845.c').read_text()
helpers = source[source.index('#define S8_DIAG_MAX_CAPTURES'):source.index('static void s8_diag_counts(')]
program = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
''' + helpers + r'''
static unsigned tests;
#define CHECK(x) do { assert(x); ++tests; } while (0)
#define DUE(ret, active, err, fail, uf, count, now, last) \
    s8_diag_capture_due(&q, ret, active, err, fail, uf, count, now, last)
int main(void) {
    struct s8_diag_queue q = {0};
    // Initial silent queue: returns are not evidence of nonzero playback.
    for (unsigned i = 0; i < 8; ++i) s8_diag_submit(&q, i, false, true);
    CHECK(!s8_diag_return(&q, 1));
    s8_diag_submit(&q, 0, true, true);
    CHECK(q.nonzero_sent == 1 && q.nonzero_slots == 1);
    CHECK(!DUE(false, true, 0, 0, 0, 0, 0, 0));
    CHECK(!s8_diag_return(&q, 2));
    s8_diag_submit(&q, 1, true, true);
    CHECK(s8_diag_return(&q, 1));
    CHECK(q.nonzero_returned == 1 && q.nonzero_slots == 2);
    CHECK(DUE(true, true, 0, 0, 0, 0, 20000, 0));
    CHECK(!DUE(true, false, 0, 0, 0, 0, 20000, 0));
    CHECK(!DUE(true, true, 1, 0, 0, 0, 20000, 0));
    CHECK(!DUE(true, true, 0, 1, 0, 0, 20000, 0));
    CHECK(!DUE(true, true, 0, 0, 1, 0, 20000, 0));
    CHECK(!DUE(true, true, 0, 0, 0, 1, 269999, 20000));
    CHECK(DUE(true, true, 0, 0, 0, 1, 270000, 20000));
    CHECK(DUE(true, true, 0, 0, 0, 7, 270000, 20000));
    CHECK(!DUE(true, true, 0, 0, 0, 8, 999999, 20000));
    CHECK(!DUE(true, true, 0, 0, 0, 8, 5019999, 20000));
    CHECK(DUE(true, true, 0, 0, 0, 8, 5020000, 20000));
    CHECK(!DUE(true, false, 0, 0, 0, 9, 10020000, 5020000));
    CHECK(!s8_diag_return(&q, 1)); // duplicate return before slot reuse
    CHECK(q.nonzero_returned == 1);
    CHECK(s8_diag_return(&q, 2));
    CHECK(!DUE(true, true, 0, 0, 0, 0, 300000, 0)); // drained queue
    s8_diag_submit(&q, 1, true, false);
    CHECK(q.nonzero_sent == 2 && q.nonzero_slots == 0);
    CHECK(!s8_diag_return(&q, 2));
    s8_diag_submit(&q, 3, true, true);
    s8_diag_submit(&q, 7, true, true);
    CHECK(s8_diag_return(&q, (1u << 3) | (1u << 7)));
    CHECK(q.nonzero_sent == 4 && q.nonzero_returned == 4);
    CHECK(q.nonzero_slots == 0);
    printf("%u diagnostic checks passed\n", tests);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / 'diag.c'
    exe = Path(tmp) / 'diag'
    c.write_text(program)
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
