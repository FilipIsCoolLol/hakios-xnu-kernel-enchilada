#!/usr/bin/env python3
"""Set SSH account passwords in a staged Procursus prefix, never in the source prefix.

Usage: mkssh.py STAGED_PREFIX
SSH_PASSWORD defaults to the requested development password, alpine.
The image carries only SHA-512 crypt hashes; init builds pwd.db before starting sshd.
"""
import os
from pathlib import Path
import re
import subprocess
import sys


def configure(prefix, password):
    prefix = Path(prefix).resolve()
    source = Path(__file__).resolve().parents[1] / 'jb/root/var/jb'
    if prefix == source.resolve():
        raise ValueError('configure a staged copy, not jb/root/var/jb')
    if not password or any(c in password for c in '\n\r\0'):
        raise ValueError('SSH_PASSWORD must be a nonempty single line')
    result = subprocess.run(['openssl', 'passwd', '-6', '-stdin'], input=password + '\n',
                            capture_output=True, text=True, check=True)
    hashed = result.stdout.strip()
    if not re.fullmatch(r'\$6\$[./0-9A-Za-z]+\$[./0-9A-Za-z]{86}', hashed):
        raise ValueError('openssl did not return a SHA-512 crypt hash')
    path = prefix / 'etc/master.passwd'
    if path.is_symlink():
        raise ValueError('the staged master.passwd must be a regular file')
    lines, seen = [], set()
    for line in path.read_text().splitlines():
        fields = line.split(':')
        if fields[0] in ('root', 'mobile'):
            if len(fields) != 10 or fields[0] in seen:
                raise ValueError('invalid or duplicate root/mobile account')
            expected_uid = '0' if fields[0] == 'root' else '501'
            if fields[2] != expected_uid:
                raise ValueError('unexpected root/mobile UID')
            seen.add(fields[0])
            fields[1], fields[5], fields[6] = hashed, '0', '0'
            line = ':'.join(fields)
        lines.append(line)
    if seen != {'root', 'mobile'}:
        raise ValueError('the staged prefix must contain both root and mobile')
    # This OpenSSH package asks getpwnam("sshd"), while the bootstrap ships "_sshd".
    # Keep the existing service identity and add the spelling the binary actually uses.
    accounts = {line.split(':', 1)[0]: line.split(':') for line in lines if line and not line.startswith('#')}
    service = accounts.get('sshd')
    if service is None:
        template = accounts.get('_sshd')
        if template is None or len(template) != 10 or template[2] == '0' or template[3] == '0':
            raise ValueError('the prefix has no unprivileged _sshd account to alias')
        service = template.copy()
        service[0], service[1] = 'sshd', '*'
        service[8], service[9] = '/var/jb/var/empty', '/var/jb/usr/bin/false'
        lines.append(':'.join(service))
    elif len(service) != 10 or service[2] == '0' or service[3] == '0':
        raise ValueError('sshd must be an unprivileged service account')
    # Replace the file so even a staged tree of hard links cannot edit the input file.
    temp = path.with_name('master.passwd.ssh-new')
    created = False
    try:
        with temp.open('x') as out:
            created = True
            os.fchmod(out.fileno(), 0o600)
            out.write('\n'.join(lines) + '\n')
        temp.replace(path)
    finally:
        if created and temp.exists():
            temp.unlink()


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    try:
        configure(sys.argv[1], os.environ.get('SSH_PASSWORD', 'alpine'))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit('mkssh.py: ' + str(error))
    print('mkssh.py: root/mobile password hashes configured in the staged prefix')
