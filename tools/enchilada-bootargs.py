#!/usr/bin/env python3
"""Validate native Enchilada switches and add compact loader essentials."""
import sys

FEATURES = {'enchilada_touch', 'enchilada_gpu', 'enchilada_wifi', 'enchilada_bluetooth', 'enchilada_torch', 'enchilada_ufs_boot', 'enchilada_ufs', 'enchilada_audio', 'enchilada_modem'}

def expand(text):
    words = text.split()
    if not any(w.partition('=')[0] in (FEATURES - {'enchilada_touch'}) | {'gpu_render'} for w in words):
        return text
    values = {}
    for w in words:
        key, sep, value = w.partition('=')
        if key in FEATURES and (not sep or value not in ('0', '1')):
            raise ValueError(f'{key} must be 0 or 1')
        if key == 'gpu_render' and (not sep or value not in ('GL', 'MT')):
            raise ValueError('gpu_render must be GL or MT')
        if key in FEATURES | {'gpu_render'}:
            if key in values and values[key] != value:
                raise ValueError(f'conflicting {key} values')
            values[key] = value
    keys = {w.partition('=')[0] for w in words}
    # The existing loader itself needs these to start the selected cores and UFS.
    defaults = ['bootcpu=7', 'cpus=6', 'loader_silence_after=120', '-enable_kprintf_spam', 'systrace=0', 'buttons=1', 'buttons_steps=5', 'dsibl=2']
    if values.get('enchilada_ufs') == '1' or values.get('enchilada_ufs_boot') == '1':
        defaults.append('ufs=2')
        # The existing loader checks this spelling before it starts the kernel.
        # Without it the loader exposes no writable Darwin data block device.
        defaults.append('ufs_write=1')
    # Existing Metal bundle tests this spelling directly; avoid rebuilding it.
    if values.get('gpu_render') == 'MT':
        defaults.extend(('metal=1', 'metal_m2v=1'))
    elif values.get('gpu_render') == 'GL':
        defaults.append('metal=0')
    return ' '.join([w for w in defaults if w.partition('=')[0] not in keys] + words)

if __name__ == '__main__':
    try:
        print(expand(sys.argv[1]))
    except (ValueError, IndexError) as exc:
        print(f'xl: {exc}', file=sys.stderr)
        sys.exit(2)
