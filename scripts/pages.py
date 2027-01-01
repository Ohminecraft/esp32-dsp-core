"""The files for the GitHub Pages of the project: the newest release and the newest pre-release for an update over WiFi.

    python scripts/pages.py <owner/repository> <folder>

A page that a device serves (dsp-control-app/js/wifi-update.js) may not read the files of a release, GitHub does not allow that to other
pages. From GitHub Pages it may. Only firmware is taken that says of itself that it can be installed over WiFi (src/utils/firmware_info.h).
Run by .github/workflows/build.yml after each release.
"""
import hashlib
import json
import os
import struct
import sys
import urllib.request

INFO, OVER_WIFI, ENDING = 0x120, 2, '_update.bin'

PAGE = '''<!DOCTYPE html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ESP32 DSP Core</title>
<style>body { max-width: 34em; margin: 12vh auto; padding: 0 1.2em; font: 17px/1.6 system-ui, sans-serif; color: #1a1a2e; } a { color: #2563eb; }</style>
<h1>ESP32 DSP Core</h1>
<p>A stereo audio DSP for the ESP32 and ESP32-S3, with an app to draw its effect graph.</p>
<p><a href="https://github.com/%(repo)s/releases">App for Windows and firmware</a><br>
<a href="https://github.com/%(repo)s/blob/release/docs/getting-started.md">Getting started / Bắt đầu</a><br>
<a href="https://github.com/%(repo)s">Source code</a></p>
</html>
'''


def ask(url, token=None):
    request = urllib.request.Request(url, headers={'User-Agent': 'pages.py', **({'Authorization': f'Bearer {token}'} if token else {})})
    with urllib.request.urlopen(request, timeout=60) as answer:
        return answer.read()


def info(data):
    """What the firmware says about itself, None = it cannot be installed over WiFi."""
    if len(data) < INFO + 68 or data[0] != 0xE9 or data[INFO:INFO + 8] != b'DSPCORE\0':
        return None
    size, _, build, version, variant, can = struct.unpack_from('<HHI16s32sI', data, INFO + 8)
    if size < 68 or not can & OVER_WIFI:
        return None
    return {'version': version.split(b'\0')[0].decode(), 'build': build, 'variant': variant.split(b'\0')[0].decode()}


def newest(releases):
    """The newest release, and a pre-release that is newer than it. GitHub gives the newest first."""
    out = []
    for r in releases:
        if r['draft']:
            continue
        out.append(r)
        if not r['prerelease']:
            break
    pre = [r for r in out if r['prerelease']]
    return pre[:1] + [r for r in out if not r['prerelease']]


def collect(releases, folder, get):
    versions = []
    for release in newest(releases):
        entry = None
        for asset in release['assets']:
            if not asset['name'].endswith(ENDING):
                continue
            data = get(asset['browser_download_url'])
            sha = hashlib.sha256(data).hexdigest()
            if asset.get('digest') not in (None, f'sha256:{sha}'):
                raise SystemExit(f"{asset['name']} of {release['tag_name']} arrived damaged")
            is_ = info(data)
            if not is_:
                continue
            entry = entry or {'tag': release['tag_name'], 'version': is_['version'], 'build': is_['build'], 'pre': release['prerelease'],
                              'date': release['published_at'], 'files': {}}
            name = f"{is_['build']}/{is_['variant']}.bin"
            os.makedirs(os.path.join(folder, 'firmware', str(is_['build'])), exist_ok=True)
            with open(os.path.join(folder, 'firmware', name), 'wb') as f:
                f.write(data)
            entry['files'][is_['variant']] = {'name': name, 'size': len(data), 'sha256': sha}
        if entry:
            versions.append(entry)
    return versions


def main(repo, folder):
    token = os.environ.get('GITHUB_TOKEN')
    releases = json.loads(ask(f'https://api.github.com/repos/{repo}/releases?per_page=50', token))
    os.makedirs(os.path.join(folder, 'firmware'), exist_ok=True)
    versions = collect(releases, folder, ask)
    with open(os.path.join(folder, 'firmware', 'index.json'), 'w', encoding='utf-8') as f:
        json.dump({'versions': versions}, f, indent=1)
    with open(os.path.join(folder, 'index.html'), 'w', encoding='utf-8') as f:
        f.write(PAGE % {'repo': repo})
    open(os.path.join(folder, '.nojekyll'), 'w').close()           # the files as they are
    for v in versions:
        print(f"{v['tag']}: {', '.join(v['files'])}")
    if not versions:
        print('No release can be installed over WiFi yet')


if __name__ == '__main__':
    main(*sys.argv[1:3])
