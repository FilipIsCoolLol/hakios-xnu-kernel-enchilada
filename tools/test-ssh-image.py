#!/usr/bin/env python3
"""Host checks of SSH image credentials and startup jobs; no phone is contacted."""
import ctypes
import ctypes.util
import importlib.util
import os
from pathlib import Path
import plistlib
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('mkssh', ROOT / 'userland/mkssh.py')
mkssh = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mkssh)


class ImageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.prefix = Path(self.tmp.name)
        (self.prefix / 'etc').mkdir()
        self.path = self.prefix / 'etc/master.passwd'
        self.original = ('root:*:0:0::0:0:Root:/var/jb/var/root:/var/jb/bin/sh\n'
                         'mobile:*:501:501::0:0:Mobile:/var/jb/var/mobile:/var/jb/bin/sh\n'
                         '_sshd:*:75:75::0:0:SSH:/var/empty:/usr/bin/false\n')
        self.path.write_text(self.original)

    def test_password_and_unrelated_account(self):
        mkssh.configure(self.prefix, 'alpine')
        fields = [line.split(':') for line in self.path.read_text().splitlines()]
        lib = ctypes.CDLL(ctypes.util.find_library('crypt'))
        lib.crypt.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        lib.crypt.restype = ctypes.c_char_p
        for account in fields[:2]:
            hashed = account[1].encode()
            self.assertEqual(lib.crypt(b'alpine', hashed), hashed)
            self.assertNotEqual(lib.crypt(b'Alpine', hashed), hashed)
        self.assertEqual(':'.join(fields[2]), self.original.splitlines()[2])
        self.assertEqual(self.path.stat().st_mode & 0o777, 0o600)

    def test_hard_link_does_not_change_source(self):
        source = self.prefix / 'original'
        self.path.rename(source)
        os.link(source, self.path)
        mkssh.configure(self.prefix, 'alpine')
        self.assertEqual(source.read_text(), self.original)
        self.assertNotEqual(self.path.stat().st_ino, source.stat().st_ino)

    def test_sshd_service_account_exists_and_is_locked(self):
        mkssh.configure(self.prefix, 'alpine')
        accounts = {line.split(':')[0]: line.split(':') for line in self.path.read_text().splitlines()}
        self.assertEqual(accounts['sshd'][2:4], accounts['_sshd'][2:4])
        self.assertEqual(accounts['sshd'][1], '*')
        self.assertEqual(accounts['sshd'][8:], ['/var/jb/var/empty', '/var/jb/usr/bin/false'])
        mkssh.configure(self.prefix, 'alpine')
        self.assertEqual(sum(line.startswith('sshd:') for line in self.path.read_text().splitlines()), 1)

    def test_privileged_sshd_account_is_refused(self):
        self.path.write_text(self.original + 'sshd:*:0:0::0:0:Bad:/var/empty:/usr/bin/false\n')
        before = self.path.read_bytes()
        with self.assertRaises(ValueError):
            mkssh.configure(self.prefix, 'alpine')
        self.assertEqual(self.path.read_bytes(), before)

    def test_invalid_input_does_not_change_accounts(self):
        for password in ('', 'bad\nvalue', 'bad\rvalue', 'bad\0value'):
            with self.assertRaises(ValueError):
                mkssh.configure(self.prefix, password)
            self.assertEqual(self.path.read_text(), self.original)

    def test_missing_account_is_refused(self):
        self.path.write_text(self.original.splitlines()[0] + '\n')
        before = self.path.read_bytes()
        with self.assertRaises(ValueError):
            mkssh.configure(self.prefix, 'alpine')
        self.assertEqual(self.path.read_bytes(), before)

    def test_source_prefix_is_refused(self):
        with self.assertRaises(ValueError):
            mkssh.configure(ROOT / 'jb/root/var/jb', 'alpine')

    def test_existing_temporary_file_is_preserved(self):
        temp = self.path.with_name('master.passwd.ssh-new')
        temp.write_text('leave this file alone')
        with self.assertRaises(FileExistsError):
            mkssh.configure(self.prefix, 'alpine')
        self.assertEqual(temp.read_text(), 'leave this file alone')
        self.assertEqual(self.path.read_text(), self.original)

    def test_startup_jobs(self):
        ssh = plistlib.loads((ROOT / 'userland/com.hakios.sshd.plist').read_bytes())
        prep = plistlib.loads((ROOT / 'userland/com.hakios.bootstrap.plist').read_bytes())
        self.assertTrue(ssh['RunAtLoad'])
        self.assertEqual(ssh['UserName'], 'root')
        self.assertEqual(ssh['ProgramArguments'], ['/var/jb/usr/sbin/sshd', '-D', '-e', '-f', '/redwood/etc/sshd_config'])
        self.assertFalse(ssh['KeepAlive']['SuccessfulExit'])
        self.assertTrue(prep['RunAtLoad'])
        self.assertTrue(prep['AbandonProcessGroup'])
        self.assertEqual(prep['ProgramArguments'], ['/var/jb/bin/sh', '/redwood/bin/procursus-bootstrap.sh'])
        persist = plistlib.loads((ROOT / 'userland/com.hakios.procursus.plist').read_bytes())
        self.assertEqual(persist['ProgramArguments'], ['/redwood/bin/procursus_store', 'watch'])
        self.assertEqual(persist['UserName'], 'root')
        self.assertFalse(persist['KeepAlive']['SuccessfulExit'])


if __name__ == '__main__':
    unittest.main()
