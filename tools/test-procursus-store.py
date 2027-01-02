#!/usr/bin/env python3
"""Exercise the production snapshot implementation on a disposable host tree."""
import fcntl, hashlib, os, pathlib, shutil, subprocess, tempfile, time, unittest
BINARY = os.environ.get('PROC_STORE_TEST_BINARY', '/tmp/hakios-procursus-store-test')
class Persistence(unittest.TestCase):
 def setUp(self):
  self.tmp=tempfile.TemporaryDirectory(prefix='hakios-procursus-');self.base=pathlib.Path(self.tmp.name)
  self.live=self.base/'live';self.store=self.base/'store';self.env=dict(os.environ,HAKIOS_PROC_TEST_BASE=str(self.base))
  for p in ['Library/dpkg/updates','etc/apt/apt.conf.d','etc/dpkg/dpkg.cfg.d','usr/bin','var/lib/apt/lists','var/cache/apt/archives','Applications/Demo.app']:(self.live/p).mkdir(parents=True,exist_ok=True)
  for p,value in [('Library/dpkg/status','Package: demo\nStatus: install ok installed\n\n'),('etc/master.passwd','root:*:0:0::0:0:root:/var/root:/bin/sh\n'),('usr/bin/dpkg','executable'),('prep.sh','bootstrap'),('Applications/Demo.app/Info.plist','app registration data')]: (self.live/p).write_text(value)
  os.chmod(self.live/'usr/bin/dpkg',0o4755)
  os.link(self.live/'usr/bin/dpkg',self.live/'usr/bin/dpkg-hardlink')
  os.symlink('dpkg',self.live/'usr/bin/dpkg-link')
  os.symlink('/private/preboot/jb/original',self.live/'bootstrap-link')
  os.mkfifo(self.live/'named-pipe',0o640)
  self.xattr=False
  try:os.setxattr(self.live/'usr/bin/dpkg','user.hakios-test',b'attribute');self.xattr=True
  except OSError:pass
  self.run_store('prepare');self.run_store('initialized')
 def tearDown(self): self.tmp.cleanup()
 def run_store(self,action,code=0,**extra):
  r=subprocess.run([BINARY,action],env=dict(self.env,**extra),capture_output=True,text=True)
  self.assertEqual(r.returncode,code,r.stderr);return r
 def clean_boot(self):
  shutil.rmtree(self.live)
  for name in ['ready','initialized','request','recovery']:(self.base/name).unlink(missing_ok=True)
 def test_roundtrip_metadata_links_and_app(self):
  self.run_store('save');self.clean_boot();self.run_store('restore')
  a=self.live/'usr/bin/dpkg';b=self.live/'usr/bin/dpkg-hardlink'
  self.assertEqual(a.stat().st_ino,b.stat().st_ino)
  self.assertEqual(a.stat().st_mode&0o7777,0o4755)
  self.assertEqual(a.stat().st_uid,os.getuid())
  self.assertEqual(os.readlink(self.live/'usr/bin/dpkg-link'),'dpkg')
  self.assertTrue((self.live/'Applications/Demo.app/Info.plist').is_file())
  self.assertEqual((self.live/'etc/apt/apt.conf.d/99hakios-rootless-space').read_text(), 'Dir::Usr "/var/jb/usr";\n')
  self.assertEqual(os.readlink(self.live/'bootstrap-link'),'/private/preboot/jb/original')
  self.assertTrue(__import__('stat').S_ISFIFO((self.live/'named-pipe').stat().st_mode))
  if self.xattr:self.assertEqual(os.getxattr(a,'user.hakios-test'),b'attribute')
 def test_failed_save_keeps_current(self):
  self.run_store('save');old=(self.store/'procursus.current').read_bytes()
  (self.live/'new-package').write_text('new')
  self.run_store('save',1,HAKIOS_PROC_FAIL_COMMIT='1')
  self.assertEqual(old,(self.store/'procursus.current').read_bytes())
 def test_corruption_falls_back_to_previous(self):
  self.run_store('save');(self.live/'second').write_text('second');self.run_store('save')
  p=self.store/'procursus.current';data=bytearray(p.read_bytes());data[-50]^=1;p.write_bytes(data)
  self.clean_boot();self.run_store('restore');self.assertFalse((self.live/'second').exists())
 def test_no_valid_snapshot_allows_original_bootstrap(self):
  self.clean_boot();self.run_store('restore',2)
 def test_restore_refuses_live_or_initialized_tree(self):
  self.run_store('save');self.run_store('restore',1)
 def test_incomplete_transaction_does_not_replace_snapshot(self):
  self.run_store('save');old=(self.store/'procursus.current').read_bytes()
  (self.live/'Library/dpkg/status').write_text('Package: demo\nStatus: install ok half-configured\n')
  self.run_store('save',1);self.assertEqual(old,(self.store/'procursus.current').read_bytes())
 def test_package_lock_defers_save(self):
  with open(self.live/'Library/dpkg/lock','w') as f:
   fcntl.lockf(f,fcntl.LOCK_EX|fcntl.LOCK_NB);self.run_store('save',1)
  self.assertFalse((self.store/'procursus.current').exists())
 def test_restart_cleans_interrupted_staging_without_losing_current(self):
  self.run_store('save');current=self.store/'procursus.current';old=current.read_bytes()
  for name in ('pending.123','previous.123'):(self.store/name).write_bytes(b'interrupted')
  self.run_store('save',1,HAKIOS_PROC_FAIL_COMMIT='1')
  self.assertEqual(current.read_bytes(),old)
  self.assertFalse((self.store/'pending.123').exists())
  self.assertFalse((self.store/'previous.123').exists())
 def test_watcher_saves_idle_prefix_edits_on_timer(self):
  current = self.store/'procursus.current'
  previous = self.store/'procursus.previous'
  preference = self.live/'etc/test-preference'
  preference.write_text('default')

  def wait_for(condition):
   deadline = time.monotonic() + 10
   while not condition():
    self.assertLess(time.monotonic(), deadline)
    time.sleep(0.05)

  with subprocess.Popen([BINARY,'watch'],env=self.env,stderr=subprocess.DEVNULL) as watcher:
   try:
    wait_for(current.is_file)
    original = current.read_bytes()
    time.sleep(5)
    self.assertFalse(previous.exists(), 'an idle timer rotated the same snapshot')
    with open(self.live/'Library/dpkg/lock','r+') as lock:
     fcntl.lockf(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
     preference.write_text('updated')
     time.sleep(5)
     self.assertEqual(current.read_bytes(),original)
    wait_for(lambda: current.read_bytes() != original)
    self.assertEqual(previous.read_bytes(),original)
   finally:
    watcher.terminate()
  self.clean_boot()
  self.run_store('restore')
  self.assertEqual(preference.read_text(),'updated')
 def test_empty_package_database_does_not_replace_snapshot(self):
  self.run_store('save');old=(self.store/'procursus.current').read_bytes()
  (self.live/'Library/dpkg/status').write_text('')
  self.run_store('save',1);self.assertEqual(old,(self.store/'procursus.current').read_bytes())
 def test_no_valid_snapshot_with_corrupt_files_allows_bootstrap(self):
  self.run_store('save');(self.store/'procursus.current').write_bytes(b'corrupt')
  self.clean_boot();self.run_store('restore',2)
 def malicious_archive(self, entries):
  import io, tarfile, struct
  data=io.BytesIO()
  with tarfile.open(fileobj=data,mode='w',format=tarfile.PAX_FORMAT) as tar:
   for name,kind,target in entries:
    info=tarfile.TarInfo(name);info.mode=0o644;info.uid=os.getuid();info.gid=os.getgid()
    if kind=='symlink':info.type=tarfile.SYMTYPE;info.linkname=target;tar.addfile(info)
    else:info.size=4;tar.addfile(info,io.BytesIO(b'evil'))
  payload=data.getvalue();self.store.mkdir(exist_ok=True)
  (self.store/'procursus.current').write_bytes(struct.pack('<8sQ32sQQ',b'HKPROC1\0',len(payload),hashlib.sha256(payload).digest(),1,0)+payload)
 def test_restore_rejects_archive_path_traversal(self):
  self.clean_boot();self.malicious_archive([('../escape','file','')])
  self.run_store('restore',2);self.assertFalse((self.base/'escape').exists());self.assertFalse(self.live.exists());self.assertTrue((self.base/'recovery').exists())
 def test_restore_rejects_writes_through_external_symlink(self):
  self.clean_boot();outside=self.base/'outside';outside.mkdir();victim=outside/'victim';victim.write_text('safe')
  self.malicious_archive([('alias','symlink',str(outside)),('alias/victim','file','')])
  self.run_store('restore',2);self.assertEqual(victim.read_text(),'safe');self.assertFalse(self.live.exists());self.assertTrue((self.base/'recovery').exists())
 def test_verified_but_unextractable_current_uses_previous_and_protects_both(self):
  self.run_store('save');(self.live/'second').write_text('second');self.run_store('save')
  self.malicious_archive([('partial','file',''),('../escape','file','')])
  current=self.store/'procursus.current';previous=self.store/'procursus.previous'
  originals=(current.read_bytes(),previous.read_bytes())
  self.clean_boot();r=self.run_store('restore')
  self.assertIn('failed extraction entry ../escape',r.stderr)
  self.assertIn('restore committed',r.stderr)
  self.assertFalse((self.live/'second').exists());self.assertFalse((self.live/'partial').exists())
  self.assertFalse(list(self.base.glob('live.restore.*')))
  self.run_store('prepare');self.run_store('initialized');self.run_store('save',1)
  self.assertEqual(originals,(current.read_bytes(),previous.read_bytes()))
 def test_both_extractions_fail_recovery_keeps_archives(self):
  self.run_store('save');seed=self.live.with_name('seed');shutil.copytree(self.live,seed,symlinks=True,ignore=shutil.ignore_patterns('named-pipe'))
  self.malicious_archive([('partial','file','')])
  current=self.store/'procursus.current';previous=self.store/'procursus.previous'
  shutil.copyfile(current,previous);originals=(current.read_bytes(),previous.read_bytes())
  self.clean_boot();r=self.run_store('restore',2)
  self.assertIn('neither snapshot restored',r.stderr);self.assertFalse(self.live.exists())
  self.assertFalse(list(self.base.glob('live.restore.*')))
  seed.rename(self.live);self.run_store('prepare');self.run_store('initialized');self.run_store('save',1)
  self.assertEqual(originals,(current.read_bytes(),previous.read_bytes()))
 def test_good_current_does_not_disable_saving(self):
  self.run_store('save');self.clean_boot();self.run_store('restore')
  self.assertFalse((self.base/'recovery').exists())
  self.run_store('prepare');self.run_store('initialized');self.run_store('save')
 def test_interrupted_staging_files_cleaned_under_restore_lock(self):
  self.run_store('save');(self.store/'pending.999').write_bytes(b'incomplete')
  (self.store/'previous.999').write_bytes(b'incomplete');(self.store/'user-notes').write_text('keep')
  self.clean_boot();self.run_store('restore')
  self.assertFalse((self.store/'pending.999').exists());self.assertFalse((self.store/'previous.999').exists())
  self.assertEqual((self.store/'user-notes').read_text(),'keep')
 def test_no_save_before_bootstrap_initialization(self):
  (self.base/'initialized').unlink();self.run_store('save',1)
if __name__=='__main__':unittest.main()
