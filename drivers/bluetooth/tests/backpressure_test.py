#!/usr/bin/env python3
"""Compile the actual bridge/slot functions with a fake one-slot Skywalk ring."""
from pathlib import Path
import subprocess, tempfile, sys
root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
prefix = "enchilada_" if (root / "enchilada_bthci.c").exists() else "hakios."
def function(text, name):
    start = text.index("\n" + name + "(") + 1
    start = text.rfind("\n", 0, text.rfind("\n", 0, start)) + 1
    brace = text.index("{", start)
    end, depth = brace + 1, 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]
hci = (root / (prefix + "bthci.c")).read_text()
sk = (root / (prefix + "btsk.c")).read_text()
code = r'''#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define __unused __attribute__((unused))
#define SAY(...) ((void)0)
#define BTHCI_TXQ 16
#define BTSK_FRAME_MAX 16
static unsigned txq_count, txq_dropped;
static bool txq_backpressured;
static uint8_t txq[BTHCI_TXQ];
static int txq_lock, btsk_lock;
static void lck_mtx_lock(int *p) {(void)p;}
static void lck_mtx_unlock(int *p) {(void)p;}
typedef int errno_t;
typedef void *kern_nexus_provider_t;
typedef void *kern_nexus_t;
typedef void *kern_channel_ring_t;
typedef uintptr_t kern_packet_t;
struct slot {int present;};
typedef struct slot *kern_channel_slot_t;
struct buf {uint8_t *base; unsigned length, offset, limit;};
typedef struct buf *kern_buflet_t;
static struct slot one;
static struct buf data;
static unsigned detached, freed, advanced, notified;
static void *btsk_tx_pp = (void *)1, *btsk_txring = (void *)2;
static kern_channel_slot_t kern_channel_get_next_slot(void *r, kern_channel_slot_t prev, void *p)
{(void)r;(void)p;return !prev && one.present ? &one : NULL;}
static kern_packet_t kern_channel_slot_get_packet(void *r, kern_channel_slot_t s)
{(void)r;(void)s;return (kern_packet_t)&data;}
static kern_buflet_t kern_packet_get_next_buflet(kern_packet_t p, kern_buflet_t prev)
{(void)p;return prev ? NULL : &data;}
static uint8_t *kern_buflet_get_data_address(kern_buflet_t b) {return b->base;}
static unsigned kern_buflet_get_data_length(kern_buflet_t b) {return b->length;}
static unsigned kern_buflet_get_data_offset(kern_buflet_t b) {return b->offset;}
static unsigned kern_buflet_get_data_limit(kern_buflet_t b) {return b->limit;}
static int kern_channel_slot_detach_packet(void *r,kern_channel_slot_t s,kern_packet_t p)
{(void)r;(void)s;(void)p;detached++;return 0;}
static void kern_pbufpool_free(void *p,kern_packet_t ph) {(void)p;(void)ph;freed++;}
static void kern_channel_advance_slot(void *r,kern_channel_slot_t s)
{(void)r;(void)s;advanced++;one.present=0;}
static int kern_channel_reclaim(void *r) {(void)r;return 0;}
static int kern_channel_notify(void *r,int flags) {(void)r;(void)flags;notified++;return 0;}
'''
code += "\n".join([function(hci, "queue_locked"), function(hci, "hakios_bthci_from_host"),
                       function(sk, "btsk_sync_tx"), function(sk, "hakios_btsk_tx_ready")])
code += r'''
int main(void) {
 uint8_t bytes[] = {99,1,2,3,4};
 data=(struct buf){bytes,4,1,5};one.present=1;txq_count=14;
 assert(btsk_sync_tx(NULL,NULL,btsk_txring,0)==0);
 assert(one.present && !detached && !freed && !advanced && txq_count==14);
 assert(txq_backpressured && txq_dropped==0);
 txq_count=0;hakios_btsk_tx_ready();assert(notified==1);
 assert(btsk_sync_tx(NULL,NULL,btsk_txring,0)==0);
 assert(!one.present && detached==1 && freed==1 && advanced==1);
 assert(txq_count==4 && memcmp(txq,bytes+1,4)==0);
 assert(btsk_sync_tx(NULL,NULL,btsk_txring,0)==0 && detached==1);
 /* Invalid buflet bounds are rejected, without an out-of-bounds copy. */
 one.present=1;data.offset=6;
 assert(btsk_sync_tx(NULL,NULL,btsk_txring,0)==0 && txq_count==4);
 puts("PASS: full queue retains slot; retry copies once; invalid buflet rejected");
}
'''
with tempfile.TemporaryDirectory(prefix="hakios-bt-test-") as temp:
    source=Path(temp)/"test.c"; source.write_text(code)
    binary=Path(temp)/"test"
    subprocess.run(["cc","-std=gnu11","-Wall","-Wextra","-fsanitize=address,undefined",str(source),"-o",str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
