"""macOS CI checks for the packaged TapeDeck zip (stdlib only; runs on GitHub's macOS runners).

  python3 tools/mac_ci.py check  <zip> <version>
      Reads the zip as shipped: Info.plist (bundle id, version, microphone / Documents / local
      network usage text, macOS 11 minimum, .tdbook document type), the executable bit, a
      Universal binary with arm64 + x86_64 slices that are both code-signed, the resource seal,
      and the docs next to the app (LICENSE, notices, a README that doesn't promise ASIO).

  python3 tools/mac_ci.py launch <zip> <version> <reports dir> <vectors.json>
      Unzips with ditto like Finder does, verifies the signature (codesign --deep --strict) and the
      CPU slices (lipo), then starts the packaged app's own headless self-tests against temp
      folders on this runner's CPU and checks their result files say PASS. A library-screen
      snapshot is taken too (best effort: a warning, not a failure, if this runner can't draw).
"""
import os
import platform
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

APP = 'TapeDeck'
BUNDLE_ID = 'com.isaac.tapedeck'
CPU_ARM64, CPU_X86_64 = 0x0100000C, 0x01000007
LC_CODE_SIGNATURE = 0x1D


def require(ok, what):
    if not ok:
        raise SystemExit('FAILED: ' + what)


def check_plist(info, version):
    require(info.get('CFBundleIdentifier') == BUNDLE_ID, 'bundle id is ' + str(info.get('CFBundleIdentifier')))
    require(info.get('CFBundleExecutable') == APP, 'executable name')
    require(info.get('CFBundleShortVersionString') == version, 'version %s != %s' % (info.get('CFBundleShortVersionString'), version))
    require('microphone' in info.get('NSMicrophoneUsageDescription', ''), 'NSMicrophoneUsageDescription missing')
    require('Documents' in info.get('NSDocumentsFolderUsageDescription', ''), 'NSDocumentsFolderUsageDescription missing')
    require(info.get('NSLocalNetworkUsageDescription'), 'NSLocalNetworkUsageDescription missing')
    require(info.get('LSMinimumSystemVersion') == '11.0', 'LSMinimumSystemVersion is ' + str(info.get('LSMinimumSystemVersion')))
    exts = [e for d in info.get('CFBundleDocumentTypes', []) for e in d.get('CFBundleTypeExtensions', [])]
    require('tdbook' in exts, '.tdbook document type missing')


def check_universal(data):
    """Both slices present and each carries an LC_CODE_SIGNATURE that points at a SuperBlob."""
    magic = data[:4]
    require(magic in (b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf'), 'not a Universal binary (thin build?)')
    wide = magic == b'\xca\xfe\xba\xbf'
    count = struct.unpack_from('>I', data, 4)[0]
    cpus = set()
    for i in range(count):
        if wide:
            cpu, _, start, length, _, _ = struct.unpack_from('>iiQQII', data, 8 + 32 * i)
        else:
            cpu, _, start, length, _ = struct.unpack_from('>iiIII', data, 8 + 20 * i)
        cpu &= 0xFFFFFFFF
        cpus.add(cpu)
        require(start + length <= len(data), 'truncated slice')
        require(struct.unpack_from('<I', data, start)[0] == 0xFEEDFACF, 'slice is not 64-bit Mach-O')
        ncmds = struct.unpack_from('<I', data, start + 16)[0]
        pos = start + 32
        for _ in range(ncmds):
            cmd, size = struct.unpack_from('<II', data, pos)
            if cmd == LC_CODE_SIGNATURE:
                off, sig_size = struct.unpack_from('<II', data, pos + 8)
                require(sig_size and off + sig_size <= length, 'signature out of bounds')
                require(data[start + off:start + off + 4] == b'\xfa\xde\x0c\xc0', 'slice signature is not a SuperBlob')
                break
            pos += size
        else:
            raise SystemExit('FAILED: unsigned slice (cpu 0x%x)' % cpu)
    require(cpus == {CPU_ARM64, CPU_X86_64}, 'expected arm64 + x86_64, got ' + ', '.join(hex(c) for c in sorted(cpus)))


def check(zip_path, version):
    with zipfile.ZipFile(zip_path) as z:
        require(z.testzip() is None, 'zip CRC error')
        names = set(z.namelist())
        prefix = APP + '.app/Contents/'
        for doc in ['LICENSE.txt', 'THIRD_PARTY_NOTICES.txt', 'README.txt']:
            require(doc in names, doc + ' missing from the zip root')
        readme = z.read('README.txt').decode('utf8')
        require('ASIO' not in readme, 'the Mac README must not mention ASIO (Windows only)')
        require('Open Anyway' in readme and 'Microphone' in readme, 'README lacks the Open Anyway / microphone steps')
        require('/tree/v' + version in readme, 'README source link does not point at tag v' + version)
        require('GNU AFFERO GENERAL PUBLIC LICENSE' in z.read('LICENSE.txt').decode('utf8'), 'LICENSE.txt is not the AGPL')
        info = plistlib.loads(z.read(prefix + 'Info.plist'))
        check_plist(info, version)
        require(prefix + '_CodeSignature/CodeResources' in names, 'no resource seal (bundle not signed?)')
        icon = info.get('CFBundleIconFile', '')
        icon = prefix + 'Resources/' + (icon if icon.endswith('.icns') else icon + '.icns')
        require(icon in names and z.read(icon)[:4] == b'icns', 'app icon missing: ' + icon)
        exe = prefix + 'MacOS/' + APP
        mode = z.getinfo(exe).external_attr >> 16
        require(mode & 0o111, 'executable bit lost in the zip (mode %o)' % mode)
        check_universal(z.read(exe))
    print('PACKAGE OK', zip_path)


def run(label, args, reports, timeout):
    log = reports / (label + '.log')
    print('::group::' + label, flush=True)
    try:
        with log.open('wb') as out:
            result = subprocess.run(args, stdout=out, stderr=subprocess.STDOUT, timeout=timeout)
        code = result.returncode
    except subprocess.TimeoutExpired:
        code = 'timeout after %d s' % timeout
    text = log.read_text('utf8', 'replace')
    print(text[-4000:])
    print('::endgroup::', flush=True)
    return code, text


def launch(zip_path, version, reports, vectors):
    reports.mkdir(parents=True, exist_ok=True)
    check(zip_path, version)
    tmp = Path(tempfile.mkdtemp(prefix='tapedeck-ci-'))
    subprocess.run(['ditto', '-x', '-k', str(zip_path), str(tmp / 'unzipped')], check=True)
    app = tmp / 'unzipped' / (APP + '.app')
    exe = app / 'Contents' / 'MacOS' / APP
    require(os.access(exe, os.X_OK), 'executable bit lost after ditto -x')
    code, _ = run('codesign-verify', ['codesign', '--verify', '--deep', '--strict', '--verbose=2', str(app)], reports, 60)
    require(code == 0, 'codesign --verify --deep --strict')
    _, details = run('codesign-details', ['codesign', '-dv', '--verbose=4', str(app)], reports, 60)
    require('Signature=adhoc' in details, 'expected an ad-hoc signature')
    code, _ = run('lipo', ['lipo', str(exe), '-verify_arch', 'arm64', 'x86_64'], reports, 60)
    require(code == 0, 'lipo -verify_arch arm64 x86_64')
    run('lipo-archs', ['lipo', '-archs', str(exe)], reports, 60)
    run('minos', ['vtool', '-show-build', str(exe)], reports, 60)
    # Gatekeeper rejects an ad-hoc app downloaded with a browser (that's the Open Anyway step);
    # files fetched by download-artifact carry no quarantine flag, so this is just for the log.
    run('spctl', ['spctl', '--assess', '--type', 'execute', '-vv', str(app)], reports, 60)
    print('Runner CPU:', platform.machine(), flush=True)

    failures = []
    work = tmp / 'work'

    # 1. Library: create / pack / import / merge in a temp folder.
    d = work / 'library'
    code, _ = run('library-selftest', [str(exe), '--ui-library-selftest=' + str(d)], reports, 180)
    result = (d / 'result.txt').read_text('utf8', 'replace') if (d / 'result.txt').exists() else ''
    if code != 0 or not result.startswith('LIBRARY_SELFTEST PASS'):
        failures.append('library self-test (exit %s): %s' % (code, result.strip() or 'no result.txt'))

    # 2. Sync engine: crypto, shared vectors, manifest, 127.0.0.1 host + client with a 50 MB WAV.
    d = work / 'sync'
    code, _ = run('sync-selftest', [str(exe), '--ui-sync-selftest=' + str(d) + '|' + str(vectors)], reports, 300)
    result = (d / 'result.txt').read_text('utf8', 'replace') if (d / 'result.txt').exists() else ''
    m = re.match(r'PASS (\d+) FAIL (\d+)', result)
    if code != 0 or not m or m.group(2) != '0' or int(m.group(1)) < 50:
        failures.append('sync self-test (exit %s): %s' % (code, result.splitlines()[0] if result else 'no result.txt'))
    if result:
        shutil.copy(d / 'result.txt', reports / 'sync_result.txt')

    # 3. Sync screens: a PC and a phone controller in one process (draws components to PNGs).
    d = work / 'sync-ui'
    code, _ = run('sync-ui-selftest', [str(exe), '--ui-sync-ui-selftest=' + str(d)], reports, 300)
    result = (d / 'ui_result.txt').read_text('utf8', 'replace') if (d / 'ui_result.txt').exists() else ''
    last = result.strip().splitlines()[-1] if result.strip() else ''
    m = re.match(r'PASS (\d+) FAIL (\d+)', last)
    if code != 0 or not m or m.group(2) != '0':
        failures.append('sync UI self-test (exit %s): %s' % (code, last or 'no ui_result.txt'))
    if result:
        shutil.copy(d / 'ui_result.txt', reports / 'sync_ui_result.txt')
    if (d / 'shots').is_dir():
        shutil.copytree(d / 'shots', reports / 'sync_ui_shots', dirs_exist_ok=True)

    # 4. The real start screen (library) at 1280x720, rendered to a PNG. Opens the audio device like
    #    a normal start; CI Macs have no microphone, so this is best effort.
    png = reports / ('library_%s.png' % platform.machine())
    code, _ = run('library-snapshot', [str(exe), '--ui-library', '--ui-library-root=' + str(work / 'snap-lib'),
                                       '--ui-recordings=' + str(work / 'snap-rec'), '--ui-exports-root=' + str(work / 'snap-out'),
                                       '--ui-size=1280x720', '--ui-snapshot=' + str(png)], reports, 120)
    if code != 0 or not png.exists() or not png.read_bytes().startswith(b'\x89PNG') or png.stat().st_size < 2048:
        print('::warning::Library snapshot not produced on this runner (exit %s); see library-snapshot.log' % code)

    shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        for f in failures:
            print('::error::' + f)
        raise SystemExit('FAILED: ' + '; '.join(failures))
    print('LAUNCH OK on', platform.machine())


if __name__ == '__main__':
    task = sys.argv[1]
    if task == 'check':
        check(Path(sys.argv[2]), sys.argv[3])
    elif task == 'launch':
        launch(Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4]), Path(sys.argv[5]))
    else:
        raise SystemExit('usage: mac_ci.py check <zip> <version> | launch <zip> <version> <reports> <vectors.json>')
