#!/usr/bin/env python3
"""Check actual startup artifacts before packaging, including executable identities."""
import pathlib, plistlib, sys
root = pathlib.Path(sys.argv[1])
programs = ['sbin/init', 'bin/child', 'bin/procursus_store', 'bin/var_store']
if (root / 'LaunchDaemons/com.hakios.enchilada-hardware.plist').is_file():
    programs.append('bin/enchilada_services')
for relative in programs:
    p = root / relative
    if not p.is_file() or p.read_bytes()[:4] != b'\xcf\xfa\xed\xfe' or not p.stat().st_mode & 0o111:
        raise SystemExit(f'Invalid or missing arm64 startup executable: {p}')
script = root / 'bin/procursus-bootstrap.sh'
source = pathlib.Path(__file__).resolve().parent.parent / 'userland/procursus-bootstrap.sh'
if not script.is_file() or script.read_bytes() != source.read_bytes() or not script.stat().st_mode & 0o111:
    raise SystemExit(f'Missing or outdated bootstrap wrapper: {script}')
for p in (root / 'LaunchDaemons').glob('com.hakios.*.plist'):
    job = plistlib.loads(p.read_bytes())
    for arg in job.get('ProgramArguments', []):
        if arg.startswith('/redwood/bin/') and not (root / arg.removeprefix('/redwood/')).is_file():
            raise SystemExit(f'{p.name} refers to missing startup program {arg}')
print('Startup artifacts: native init, child, saver, raw-store guard and job paths verified')
