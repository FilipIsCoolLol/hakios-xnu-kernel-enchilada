#!/usr/bin/env python3
# DARWIN_WRITE_TWRP_DYNAMIC = 1
"""Write an image into the phone's `darwin` partition, and nowhere else.

Works with an already-root TWRP ADB shell or rooted Android ADB.

usage:
  darwin-write.py check                 inspect the live GPT and Darwin partition (read only)
  darwin-write.py sum BLOCK COUNT       SHA-256 of COUNT 4096-byte blocks (read only)
  darwin-write.py plan IMAGE BLOCK      print checks and intended write (read only)
  darwin-write.py write IMAGE BLOCK     with DARWIN_WRITE=yes: write, read back and compare
  darwin-write.py zero BLOCK COUNT      with DARWIN_WRITE=yes: zero, read back and compare
  darwin-write.py selftest              run refusal tests and inspect GPT (read only)

Blocks are relative to the start of the Darwin partition, each 4096 bytes.
The first 1374208 blocks are protected and cannot be written by this tool.
The partition number, start/end LBAs, unique GUID and by-name path are read
from the phone's current GPT. No old sda34 / fixed-LBA assumptions remain.

This tool does not repartition, format APFS, install a boot image, or boot iOS.
Every write remains explicit and requires DARWIN_WRITE=yes.
"""
import binascii
import hashlib
import os
import re
import shlex
import struct
import subprocess
import sys
import time
import uuid

NAME = 'darwin'
TYPE = '7C3457EF-0000-11AA-AA11-00306543ECAC'  # Apple APFS
LUN = 0
BS = 4096
PROTECTED = 1374208  # preserve the already-laid-out root volume at the partition start
MIN_BLOCKS = 5242875  # kernel/loader minimum for the 20 GiB Darwin partition

# Filled from the live GPT by identity().
PARTN = None
FIRST = None
LAST = None
BLOCKS = None
UNIQUE = None
DEV = None
NODE = None
DISK = '/dev/block/sda'  # the OnePlus 6 UFS logical unit 0
TMP = None

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOG = os.path.join(ROOT, 'logs', 'darwin-write.log')
_ADB_MODE = None


class Refused(Exception):
    pass


def log(line):
    os.makedirs(os.path.dirname(LOG), exist_ok=True)
    with open(LOG, 'a', encoding='utf-8') as f:
        f.write('%s %s\n' % (time.strftime('%Y-%m-%d %H:%M:%S'), line))
    print('darwin-write: ' + line)


def adb_mode(refresh=False):
    """Return 'root' for TWRP's root adbd or 'su' for rooted Android."""
    global _ADB_MODE
    if _ADB_MODE is not None and not refresh:
        return _ADB_MODE
    try:
        p = subprocess.run(['adb', 'exec-out', 'id', '-u'], capture_output=True, timeout=15)
    except (OSError, subprocess.TimeoutExpired) as e:
        raise Refused('cannot run adb: %s' % e)
    if p.returncode == 0 and p.stdout.strip() == b'0':
        _ADB_MODE = 'root'
        return _ADB_MODE
    try:
        p = subprocess.run(['adb', 'exec-out', 'su', '-c', 'id -u'], capture_output=True, timeout=15)
    except (OSError, subprocess.TimeoutExpired) as e:
        raise Refused('cannot probe rooted ADB: %s' % e)
    if p.returncode == 0 and p.stdout.strip() == b'0':
        _ADB_MODE = 'su'
        return _ADB_MODE
    detail = (p.stdout + p.stderr).decode(errors='replace').strip()[-250:]
    raise Refused('ADB is not root. In TWRP, `adb shell id` should show uid=0. ' + detail)


def phone(script, binary=False, timeout=3600):
    """Run a script on the phone with stdin. TWRP does not need `su`."""
    mode = adb_mode()
    argv = ['adb', 'shell', 'sh', '-s'] if mode == 'root' else ['adb', 'shell', 'su', '-c', 'sh']
    try:
        r = subprocess.run(argv, input=script.encode(), capture_output=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        raise Refused('phone shell failed: %s' % e)
    if r.returncode != 0:
        raise Refused('phone shell exited %d: %s' %
                      (r.returncode, (r.stdout + r.stderr).decode(errors='replace')[-500:]))
    return r.stdout if binary else r.stdout.decode(errors='replace')


def phone_bytes(command, timeout=600):
    """Run a binary-output command without a PTY, preserving every byte."""
    mode = adb_mode()
    argv = ['adb', 'exec-out', 'sh', '-c', command] if mode == 'root' else ['adb', 'exec-out', 'su', '-c', command]
    try:
        r = subprocess.run(argv, capture_output=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        raise Refused('binary phone read failed: %s' % e)
    if r.returncode != 0:
        raise Refused('binary phone read exited %d: %s' %
                      (r.returncode, (r.stdout + r.stderr).decode(errors='replace')[-300:]))
    return r.stdout


def remote_text(command):
    return phone(command + '\n')


def read_gpt_image(header_lba, disk=DISK):
    """Read one GPT header and its entry array, with lengths taken from the header."""
    hdr = phone_bytes('dd if=%s bs=%d skip=%d count=1 2>/dev/null' % (disk, BS, header_lba))
    if len(hdr) != BS or hdr[:8] != b'EFI PART':
        raise Refused('no complete GPT header at LBA %d' % header_lba)
    ent_lba, n, esize = struct.unpack_from('<QII', hdr, 72)
    if n < 1 or n > 4096 or esize != 128:
        raise Refused('unsupported GPT geometry: %d entries of %d bytes' % (n, esize))
    table_bytes = n * esize
    table_blocks = (table_bytes + BS - 1) // BS
    table_pad = phone_bytes('dd if=%s bs=%d skip=%d count=%d 2>/dev/null' %
                            (disk, BS, ent_lba, table_blocks))
    if len(table_pad) != table_blocks * BS:
        raise Refused('GPT entry array read was short (%d bytes)' % len(table_pad))
    return hdr + table_pad, table_pad[:table_bytes]


def parse_gpt(raw):
    """Parse one header followed by its entry array. Return (problems, info)."""
    bad = []
    if len(raw) < 2 * BS:
        return ['GPT data is shorter than one header and one table block'], None
    hdr = raw[:BS]
    if hdr[:8] != b'EFI PART':
        return ['no GPT header signature'], None
    hsize = struct.unpack_from('<I', hdr, 12)[0]
    hcrc = struct.unpack_from('<I', hdr, 16)[0]
    if hsize < 92 or hsize > BS:
        return ['invalid GPT header size %d' % hsize], None
    h = bytearray(hdr[:hsize])
    h[16:20] = b'\0\0\0\0'
    got_hcrc = binascii.crc32(bytes(h)) & 0xffffffff
    if got_hcrc != hcrc:
        bad.append('GPT header CRC wrong (%08x != %08x)' % (got_hcrc, hcrc))
    current_lba, backup_lba, first_usable, last_usable = struct.unpack_from('<QQQQ', hdr, 24)
    disk_guid = str(uuid.UUID(bytes_le=hdr[56:72])).upper()
    ent_lba, n, esize = struct.unpack_from('<QII', hdr, 72)
    tcrc = struct.unpack_from('<I', hdr, 88)[0]
    if n < 1 or n > 4096 or esize != 128:
        return bad + ['unsupported GPT entry geometry (%d entries of %d bytes)' % (n, esize)], None
    table_bytes = n * esize
    table_blocks = (table_bytes + BS - 1) // BS
    if len(raw) < BS + table_blocks * BS:
        return bad + ['GPT entry array is truncated'], None
    table = raw[BS:BS + table_bytes]
    got_tcrc = binascii.crc32(table) & 0xffffffff
    if got_tcrc != tcrc:
        bad.append('GPT table CRC wrong (%08x != %08x)' % (got_tcrc, tcrc))
    entries = []
    darwins = []
    for i in range(n):
        e = table[i * esize:(i + 1) * esize]
        if e[:16] == b'\0' * 16:
            continue
        try:
            typ = str(uuid.UUID(bytes_le=e[:16])).upper()
            uniq = str(uuid.UUID(bytes_le=e[16:32])).upper()
            name = e[56:128].decode('utf-16le', errors='strict').rstrip('\0')
        except (ValueError, UnicodeDecodeError):
            bad.append('GPT entry %d has an invalid GUID or name' % (i + 1))
            continue
        first, last = struct.unpack_from('<QQ', e, 32)
        item = {'number': i + 1, 'type': typ, 'unique': uniq, 'name': name,
                'first': first, 'last': last, 'raw': e}
        entries.append(item)
        if name == NAME:
            darwins.append(item)
    info = {'current_lba': current_lba, 'backup_lba': backup_lba,
            'first_usable': first_usable, 'last_usable': last_usable,
            'disk_guid': disk_guid, 'entries_lba': ent_lba, 'count': n,
            'entry_size': esize, 'table_blocks': table_blocks,
            'table': table, 'entries': entries, 'darwins': darwins}
    return bad, info


def check_gpt(raw):
    """Check GPT integrity and identity against the entry discovered by identity()."""
    bad, info = parse_gpt(raw)
    if info is None:
        return bad
    if len(info['darwins']) != 1:
        return bad + ['expected exactly one GPT entry named darwin, found %d' % len(info['darwins'])]
    d = info['darwins'][0]
    if d['type'] != TYPE:
        bad.append('darwin type GUID is %s, not APFS %s' % (d['type'], TYPE))
    if PARTN is not None and d['number'] != PARTN:
        bad.append('darwin entry number changed (%d != %d)' % (d['number'], PARTN))
    if FIRST is not None and d['first'] != FIRST:
        bad.append('darwin first LBA changed (%d != %d)' % (d['first'], FIRST))
    if LAST is not None and d['last'] != LAST:
        bad.append('darwin last LBA changed (%d != %d)' % (d['last'], LAST))
    if UNIQUE is not None and d['unique'] != UNIQUE:
        bad.append('darwin unique GUID changed (%s != %s)' % (d['unique'], UNIQUE))
    if d['last'] > info['last_usable'] or d['first'] < info['first_usable']:
        bad.append('darwin lies outside GPT usable LBAs')
    for e in info['entries']:
        if e['name'] != NAME and e['first'] <= d['last'] and e['last'] >= d['first']:
            bad.append('GPT entry %d (%s) overlaps darwin' % (e['number'], e['name']))
    return bad


def identity():
    """Read both GPT copies and sysfs; populate the current Darwin identity."""
    global PARTN, FIRST, LAST, BLOCKS, UNIQUE, DEV, NODE
    # The current OnePlus 6 loader identifies logical unit 0 as /dev/block/sda.
    disk_bytes_text = phone('blockdev --getsize64 %s\nblockdev --getss %s\n' % (DISK, DISK)).splitlines()
    if len(disk_bytes_text) < 2:
        raise Refused('could not read UFS LUN 0 geometry')
    try:
        disk_bytes, sector_size = int(disk_bytes_text[0].strip()), int(disk_bytes_text[1].strip())
    except ValueError:
        raise Refused('unexpected blockdev geometry output: %r' % disk_bytes_text[:2])
    if sector_size != BS or disk_bytes % BS:
        raise Refused('LUN 0 reports %d-byte sectors or a non-4096-aligned size; expected 4096' % sector_size)
    total_blocks = disk_bytes // BS

    primary_raw, primary_table = read_gpt_image(1)
    primary_bad, p = parse_gpt(primary_raw)
    if p is None:
        raise Refused('primary GPT: ' + '; '.join(primary_bad))
    primary_bad += check_gpt(primary_raw)
    if p['current_lba'] != 1 or p['backup_lba'] != total_blocks - 1:
        primary_bad.append('primary GPT header does not describe this disk geometry')
    if p['backup_lba'] >= total_blocks:
        primary_bad.append('primary GPT points beyond the end of LUN 0')
    if len(p['darwins']) != 1:
        primary_bad.append('expected exactly one partition named darwin, found %d' % len(p['darwins']))
    if primary_bad:
        raise Refused('primary GPT: ' + '; '.join(dict.fromkeys(primary_bad)))
    d = p['darwins'][0]
    if d['type'] != TYPE:
        raise Refused('darwin partition type is not the Apple APFS container GUID')
    PARTN, FIRST, LAST = d['number'], d['first'], d['last']
    BLOCKS, UNIQUE = LAST - FIRST + 1, d['unique']
    if BLOCKS < MIN_BLOCKS:
        raise Refused('darwin is too small: %d blocks; at least %d required' % (BLOCKS, MIN_BLOCKS))
    if FIRST < p['first_usable'] or LAST > p['last_usable']:
        raise Refused('darwin entry is outside the GPT usable range')

    # Verify backup GPT header and table, not just the primary copy.
    backup_raw, backup_table = read_gpt_image(p['backup_lba'])
    backup_bad, b = parse_gpt(backup_raw)
    if b is None:
        raise Refused('backup GPT: ' + '; '.join(backup_bad))
    if b['current_lba'] != total_blocks - 1 or b['backup_lba'] != 1:
        backup_bad.append('backup GPT header has incorrect current/alternate LBAs')
    if b['table'] != p['table']:
        backup_bad.append('primary and backup GPT entry arrays differ')
    if b['disk_guid'] != p['disk_guid']:
        backup_bad.append('primary and backup GPT disk GUIDs differ')
    if backup_bad:
        raise Refused('backup GPT: ' + '; '.join(dict.fromkeys(backup_bad)))

    NODE = '%s%d' % (DISK, PARTN)
    # Prefer a real by-name link, but recovery may not create one for a newly-added partition.
    link_output = phone("""
for d in /dev/block/bootdevice/by-name /dev/block/by-name; do
    if [ -e "$d/darwin" ]; then
        p=$(readlink -f "$d/darwin")
        if [ "$p" = "%(node)s" ]; then echo "$d/darwin"; exit 0; fi
    fi
done
exit 0
""" % {'node': NODE}).strip()
    DEV = link_output.splitlines()[-1].strip() if link_output else NODE
    if not DEV.startswith('/dev/block/'):
        raise Refused('resolved Darwin device path is not under /dev/block: %r' % DEV)

    # Verify kernel partition metadata, name, parent disk and UFS LUN 0.
    part_name = os.path.basename(NODE)
    sysfs = '/sys/class/block/' + part_name
    disk_name = os.path.basename(DISK)
    script = """
set -e
printf 'node='; readlink -f %(dev)s
printf 'lun='; readlink -f /sys/class/block/%(disk)s/device
printf 'partition='; cat %(sysfs)s/partition
printf 'start='; cat %(sysfs)s/start
printf 'size='; cat %(sysfs)s/size
printf 'name='; sed -n 's/^PARTNAME=//p' %(sysfs)s/uevent
printf 'bytes='; blockdev --getsize64 %(dev)s
""" % {'dev': DEV, 'disk': disk_name, 'sysfs': sysfs}
    facts_out = phone(script)
    facts = {}
    for line in facts_out.splitlines():
        if '=' in line:
            k, v = line.split('=', 1)
            facts[k] = v.strip()
    want = {'node': NODE, 'partition': str(PARTN), 'start': str(FIRST * BS // 512),
            'size': str(BLOCKS * BS // 512), 'name': NAME, 'bytes': str(BLOCKS * BS)}
    bad = ['%s is %r, expected %r' % (k, facts.get(k), v) for k, v in want.items() if facts.get(k) != v]
    lun_path = facts.get('lun', '')
    if 'ufshc' not in lun_path or not lun_path.endswith(':%d' % LUN):
        bad.append('sda sysfs path %r does not identify UFS logical unit 0' % lun_path)
    if bad:
        raise Refused('Darwin partition/sysfs mismatch: ' + '; '.join(bad))
    return ('darwin is %s, entry %d, LUN %d, LBA %d..%d (%d blocks of %d), APFS type %s, unique GUID %s' %
            (NODE, PARTN, LUN, FIRST, LAST, BLOCKS, BS, TYPE, UNIQUE))


def blocks_ok(block, count):
    if not (isinstance(block, int) and isinstance(count, int)):
        raise Refused('blocks must be whole numbers')
    if count <= 0:
        raise Refused('nothing to write (%d blocks)' % count)
    if block < PROTECTED:
        raise Refused('block %d is in the protected prefix (blocks 0..%d)' % (block, PROTECTED - 1))
    if block + count > BLOCKS:
        raise Refused('blocks %d..%d go past darwin end (%d blocks)' % (block, block + count - 1, BLOCKS))


def blocks_ok_read(block, count):
    if count <= 0 or block < 0 or block + count > BLOCKS:
        raise Refused('blocks %d..%d are not inside darwin' % (block, block + count - 1))


def number(s):
    if not s.isdigit():
        raise Refused('%r is not a block number' % s)
    return int(s)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                return h.hexdigest()
            h.update(b)


def sha256_zeros(n):
    h = hashlib.sha256()
    z = b'\0' * (1 << 20)
    while n > 0:
        h.update(z[:min(n, len(z))])
        n -= min(n, len(z))
    return h.hexdigest()


def phone_sum(block, count):
    blocks_ok_read(block, count)
    out = phone('dd if=%s bs=%d skip=%d count=%d 2>/dev/null | sha256sum\n' % (DEV, BS, block, count)).split()
    if not out or not re.fullmatch(r'[0-9a-f]{64}', out[0]):
        raise Refused('phone did not return a valid SHA-256 for the requested range')
    return out[0]


def guarded(command):
    """Revalidate target node, GPT name and exact geometry in the same shell before a write."""
    part_name = os.path.basename(NODE)
    sysfs = '/sys/class/block/' + part_name
    return ("""set -e
 t=$(readlink -f %(dev)s)
 s=$(blockdev --getsize64 %(dev)s)
 p=$(cat %(sysfs)s/partition)
 st=$(cat %(sysfs)s/start)
 z=$(cat %(sysfs)s/size)
 n=$(sed -n 's/^PARTNAME=//p' %(sysfs)s/uevent)
 if [ "$t" = %(node)s ] && [ "$s" = %(bytes)d ] && [ "$p" = %(partn)d ] && \\
    [ "$st" = %(start)d ] && [ "$z" = %(size)d ] && [ "$n" = darwin ]; then
     %(cmd)s
 else
     echo "REFUSED: target identity changed: $t $s $p $st $z $n" >&2
     exit 3
 fi
""" % {'dev': DEV, 'sysfs': sysfs, 'node': NODE, 'bytes': BLOCKS * BS,
       'partn': PARTN, 'start': FIRST * BS // 512, 'size': BLOCKS * BS // 512, 'cmd': command})


def remote_temp(size):
    """Choose writable phone storage with enough free bytes for a staged image."""
    need_k = (size + (64 << 20) + 1023) // 1024
    script = """
need=%d
for d in /data/local/tmp /tmp /mnt/usb_otg /external_sd /sdcard/Download; do
    [ -d "$d" ] || continue
    probe="$d/.darwin-write-probe-$$"
    ( : > "$probe" ) 2>/dev/null || continue
    rm -f "$probe"
    free=$(df -Pk "$d" 2>/dev/null | awk 'END {print $4}')
    case "$free" in ''|*[!0-9]*) continue ;; esac
    if [ "$free" -ge "$need" ]; then printf '%%s\\n' "$d"; exit 0; fi
done
exit 4
""" % need_k
    out = phone(script).strip()
    if not out:
        raise Refused('no writable phone directory has enough free space for this image plus 64 MiB; mount /data in TWRP or provide external storage')
    directory = out.splitlines()[-1].strip()
    if not directory.startswith('/') or any(c in directory for c in " '\"\n"):
        raise Refused('phone returned an unsafe temporary directory: %r' % directory)
    return directory.rstrip('/') + '/darwin-write.img'


def prepare(image, block):
    size = os.path.getsize(image)
    if size == 0 or size % BS:
        raise Refused('%s is %d bytes, not a non-empty multiple of %d' % (image, size, BS))
    count = size // BS
    blocks_ok(block, count)
    return count


def cmd_plan(image, block, write=False):
    who = identity()
    count = prepare(image, block)
    digest = sha256_file(image)
    remote_note = 'remote staging directory selected at write time'
    log('%s: %s (%d blocks, sha256 %s) at darwin blocks %d..%d (bytes %d..%d); target %s; %s' %
        ('write' if write else 'plan', image, count, digest, block, block + count - 1,
         block * BS, (block + count) * BS - 1, DEV, who))
    if not write:
        dd = 'dd if=<staged-image> of=%s bs=%d seek=%d count=%d conv=notrunc,fsync' % (shlex.quote(DEV), BS, block, count)
        log('plan only: would run ' + dd + '; ' + remote_note + '; no phone storage was written')
        return
    if os.environ.get('DARWIN_WRITE') != 'yes':
        raise Refused('DARWIN_WRITE=yes is not set: nothing written')
    remote = remote_temp(os.path.getsize(image))
    r = subprocess.run(['adb', 'push', image, remote], capture_output=True, text=True, timeout=3600)
    if r.returncode != 0:
        raise Refused('adb push failed: ' + (r.stderr or r.stdout).strip()[-400:])
    try:
        there = phone('sha256sum %s\n' % shlex.quote(remote)).split()
        if not there or there[0] != digest:
            raise Refused('staged image SHA-256 does not match the host image')
        identity()  # re-read both GPTs and sysfs immediately before writing
        dd = ('dd if=%s of=%s bs=%d seek=%d count=%d conv=notrunc,fsync' %
              (shlex.quote(remote), shlex.quote(DEV), BS, block, count))
        out = phone(guarded(dd), timeout=3600)
        log('dd: ' + ' '.join(out.split()))
        back = phone_sum(block, count)
        log('readback blocks %d..%d: sha256 %s -- %s' %
            (block, block + count - 1, back, 'the same' if back == digest else 'DIFFERENT'))
        if back != digest:
            raise Refused('readback differs from the host image')
    finally:
        phone('rm -f %s\n' % shlex.quote(remote))


def cmd_zero(block, count):
    who = identity()
    blocks_ok(block, count)
    log('zero: darwin blocks %d..%d; %s' % (block, block + count - 1, who))
    if os.environ.get('DARWIN_WRITE') != 'yes':
        raise Refused('DARWIN_WRITE=yes is not set: nothing written')
    identity()
    dd = ('dd if=/dev/zero of=%s bs=%d seek=%d count=%d conv=notrunc,fsync' %
          (shlex.quote(DEV), BS, block, count))
    out = phone(guarded(dd), timeout=3600)
    log('dd: ' + ' '.join(out.split()))
    back, want = phone_sum(block, count), sha256_zeros(count * BS)
    log('readback blocks %d..%d: %s' % (block, block + count - 1, 'zeros' if back == want else 'NOT ZEROS ' + back))
    if back != want:
        raise Refused('readback is not all zeros')


def cmd_selftest():
    identity()
    ok = True
    cases = ((PROTECTED - 1, 1, 'last protected block'), (0, 1, 'partition start'),
             (BLOCKS - 100, 256, 'past partition end'), (BLOCKS, 1, 'right after partition'),
             (-1, 1, 'before partition'), (PROTECTED, 0, 'zero-length write'), (10 ** 12, 1, 'far outside'))
    for block, count, why in cases:
        try:
            blocks_ok(block, count)
            log('selftest: %s was NOT refused' % why)
            ok = False
        except Refused as e:
            log('selftest: %s refused: %s' % (why, e))
    for s in ('-5', '1e6', '0x100', ''):
        try:
            number(s)
            ok = False
            log('selftest: block %r was NOT refused' % s)
        except Refused as e:
            log('selftest: block %r refused: %s' % (s, e))

    raw, _ = read_gpt_image(1)
    log('selftest: live primary GPT: %s' % ('; '.join(check_gpt(raw)) or 'valid Darwin entry'))
    ok &= not check_gpt(raw)
    def entry_off(field):
        return BS + (PARTN - 1) * 128 + field
    for what, off, value in (('type GUID', entry_off(0), None), ('unique GUID', entry_off(20), None),
                             ('first LBA', entry_off(32), struct.pack('<Q', FIRST - 8)),
                             ('last LBA', entry_off(40), struct.pack('<Q', LAST + 1)),
                             ('name', entry_off(56), 'Darwin'.encode('utf-16le'))):
        bad = bytearray(raw)
        if value is None:
            bad[off] ^= 1
        else:
            bad[off:off + len(value)] = value
        n = struct.unpack_from('<I', bad, 80)[0]
        struct.pack_into('<I', bad, 88, binascii.crc32(bytes(bad[BS:BS + n * 128])) & 0xffffffff)
        hsize = struct.unpack_from('<I', bad, 12)[0]
        h = bytearray(bad[:hsize])
        h[16:20] = b'\0' * 4
        struct.pack_into('<I', bad, 16, binascii.crc32(bytes(h)) & 0xffffffff)
        problems = check_gpt(bytes(bad))
        log('selftest: GPT with %s changed: %s' % (what, '; '.join(problems) if problems else 'NOT refused'))
        ok &= bool(problems)
    bad = bytearray(raw)
    bad[BS + (PARTN - 1) * 128 + 40] ^= 1
    problems = check_gpt(bytes(bad))
    log('selftest: GPT byte changed without fixing CRC: %s' % ('; '.join(problems) or 'NOT refused'))
    ok &= bool(problems)
    log('selftest: %s' % ('all refusals behaved correctly' if ok else 'FAILED'))
    return ok


def main():
    a = sys.argv[1:]
    try:
        if a == ['check']:
            log('check: ' + identity())
        elif len(a) == 3 and a[0] == 'sum':
            block, count = number(a[1]), number(a[2])
            who = identity()
            blocks_ok_read(block, count)
            log('sum: darwin blocks %d..%d: sha256 %s; %s' %
                (block, block + count - 1, phone_sum(block, count), who))
        elif len(a) == 3 and a[0] in ('plan', 'write'):
            cmd_plan(a[1], number(a[2]), write=(a[0] == 'write'))
        elif len(a) == 3 and a[0] == 'zero':
            cmd_zero(number(a[1]), number(a[2]))
        elif a == ['selftest']:
            sys.exit(0 if cmd_selftest() else 1)
        else:
            sys.exit(__doc__)
    except Refused as e:
        try:
            log('REFUSED %s: %s' % (' '.join(a), e))
        except Exception:
            print('darwin-write: REFUSED: ' + str(e), file=sys.stderr)
        sys.exit(2)


if __name__ == '__main__':
    main()
