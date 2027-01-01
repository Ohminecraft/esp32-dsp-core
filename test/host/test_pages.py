"""scripts/pages.py: which firmware of which release gets to the GitHub Pages. No network.
   python test_pages.py
"""
import hashlib
import json
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'scripts'))
import pages

fails = 0


def check(ok, name, more=None):
    global fails
    print(f"{'PASS' if ok else 'FAIL'}  pages: {name}")
    if not ok:
        fails += 1
        print('     ', more)


def firmware(variant, build, can=3, size=68, version='2.2'):
    b = bytearray(os.urandom(6000))
    b[0] = 0xE9
    struct.pack_into('<8sHHI16s32sI', b, 0x120, b'DSPCORE', size, 1, build, version.encode(), variant.encode(), can)
    return bytes(b)


store = {}


def release(tag, pre, build, variants, can=3, **more):
    assets = []
    for v in variants:
        for name in (f'{v}_update.bin', f'{v}_install.bin'):
            url = f'https://x/{tag}/{name}'
            store[url] = firmware(v, build, can)
            assets.append({'name': name, 'browser_download_url': url, 'digest': 'sha256:' + hashlib.sha256(store[url]).hexdigest()})
    return {'tag_name': tag, 'prerelease': pre, 'draft': False, 'published_at': '2027-01-02T00:00:00Z', 'assets': assets, **more}


def run(releases):
    folder = tempfile.mkdtemp()
    return pages.collect(releases, folder, store.__getitem__), folder


full = release('v2.2', False, 80, ['esp32s3_full', 'esp32_full'])
serial = release('v2.2', False, 80, ['esp32s3_serial'], can=1)
new, draft = release('v2.3-pre+82', True, 82, ['esp32s3_full']), release('v9', False, 99, ['esp32s3_full'], draft=True)
between, old = release('v2.3-pre+81', True, 81, ['esp32s3_full']), release('v2.1', False, 70, ['esp32s3_full'])
full['assets'] += serial['assets'] + [{'name': 'dsp_control_app_setup.exe', 'browser_download_url': 'none'}]

v, folder = run([draft, new, between, full, old])
check([x['tag'] for x in v] == ['v2.3-pre+82', 'v2.2'] and [x['pre'] for x in v] == [True, False], 'the newest pre-release and the newest release', v)
check(list(v[1]['files']) == ['esp32s3_full', 'esp32_full'], 'only firmware that can be installed over WiFi', v[1]['files'])
f = v[1]['files']['esp32_full']
with open(os.path.join(folder, 'firmware', f['name']), 'rb') as file:
    b = file.read()
check(b == store['https://x/v2.2/esp32_full_update.bin'] and hashlib.sha256(b).hexdigest() == f['sha256'] and len(b) == f['size'], 'the files are there', f)
check([x['tag'] for x in run([full, between, old])[0]] == ['v2.2'], 'a pre-release that is older than the release is left out')
check(run([release('v2.0', False, 69, ['esp32s3_full'], can=1)])[0] == [], 'nothing to install: an empty list')
check(pages.info(firmware('x', 1, size=64)) is None and pages.info(b'\xE9' + bytes(7000)) is None and pages.info(b'') is None, 'older firmware, and something else')
store['https://x/v2.2/esp32_full_update.bin'] += b'1'
try:
    run([full]); damaged = ''
except SystemExit as e:
    damaged = str(e)
check('damaged' in damaged, 'a damaged download ends it', damaged)
sys.exit(1 if fails else 0)
