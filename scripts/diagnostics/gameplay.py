"""Offscreen native-D3D12 game run. Does not install a Windows package."""
import argparse
import csv
import datetime
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import sys
import uuid
import zipfile

from isolated_process import run


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def serialized_gameplay():
    import contextlib
    import msvcrt
    import tempfile
    import time

    @contextlib.contextmanager
    def lock():
        path = Path(tempfile.gettempdir()) / 'rpcs3-xbox-gameplay.lock'
        with path.open('a+b') as file:
            file.seek(0, 2)
            if not file.tell():
                file.write(b'0')
                file.flush()
            while True:
                file.seek(0)
                try:
                    msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except OSError:
                    time.sleep(.25)
            try:
                yield
            finally:
                file.seek(0)
                msvcrt.locking(file.fileno(), msvcrt.LK_UNLCK, 1)
    return lock()


def main():
    from PIL import Image
    p = argparse.ArgumentParser()
    p.add_argument('--firmware', required=True, type=Path)
    p.add_argument('--package', required=True, type=Path)
    p.add_argument('--license', type=Path, help='User-provided 16-byte RAP copied only into the isolated test profile')
    p.add_argument('--executable', required=True, type=Path)
    p.add_argument('--runtime', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--seconds', type=int, default=180)
    p.add_argument('--startup-seconds', type=int, default=600, help='Separate first-boot/LLVM preparation budget')
    p.add_argument('--input-script', type=Path)
    p.add_argument('--menu-script', type=Path, help='Timed emulator menu actions on the owned emulator thread')
    p.add_argument('--savestate-compatible', action='store_true')
    p.add_argument('--native-overlays', action='store_true')
    p.add_argument('--recording-reset', action='store_true')
    p.add_argument('--reuse-run', type=Path)
    p.add_argument('--warm-cache-run', type=Path)
    p.add_argument('--debugger', type=Path)
    p.add_argument('--build-command', type=Path)
    p.add_argument('--gpu-debug', action='store_true')
    p.add_argument('--dump-shaders', action='store_true')
    p.add_argument('--performance-qos', action='store_true')
    p.add_argument('--rsx-idle-sleep', type=int, choices=range(0,2001), metavar='0..2000')
    p.add_argument('--boot', type=Path)
    a = p.parse_args()
    if not 15 <= a.seconds <= 7200 or not 15 <= a.startup_seconds <= 7200:
        p.error('Run and startup budgets must be between 15 and 7200 seconds')
    root = a.output.resolve() / (datetime.datetime.now().strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:8])
    runtime, user = root / 'runtime', root / 'user'
    runtime.mkdir(parents=True)
    user.mkdir()
    if a.build_command:
        built = run(['cmd.exe', '/d', '/c', a.build_command.resolve()], Path(__file__).resolve().parents[2], root / 'build.log', 900)
        if built['exit_code'] or built['timed_out']:
            raise RuntimeError('Gameplay harness build failed: ' + str(root / 'build.log'))
    for name in ['firmware', 'package', 'executable']:
        path = getattr(a, name).resolve()
        if not path.is_file():
            raise RuntimeError('Missing ' + name + ': ' + str(path))
    if a.reuse_run:
        previous = json.loads((a.reuse_run / 'summary.json').read_text())
        if previous['firmware']['sha256'] != digest(a.firmware) or previous['game']['sha256'] != digest(a.package):
            raise RuntimeError('Reuse source must have the same firmware and PKG')
        shutil.copytree(a.reuse_run / 'user/rpcs3', user / 'rpcs3', ignore=shutil.ignore_patterns('RPCS3*.log*'))
        shutil.copy2(a.reuse_run / 'user/firmware.ready', user / 'firmware.ready')
    if a.warm_cache_run:
        warmed = json.loads((a.warm_cache_run / 'summary.json').read_text())
        if warmed['firmware']['sha256'] != digest(a.firmware) or warmed['game']['sha256'] != digest(a.package):
            raise RuntimeError('Warm cache source must match firmware and PKG')
        shutil.copytree(a.warm_cache_run / 'user/rpcs3/cache', user / 'rpcs3/cache', dirs_exist_ok=True)
    if a.license:
        license_path = a.license.resolve()
        if not re.fullmatch(r'[A-Za-z0-9_-]+\.rap', license_path.name) or license_path.stat().st_size != 16:
            raise RuntimeError('Expected a named 16-byte .rap license file')
        licenses = user / 'rpcs3/dev_hdd0/home/00000001/exdata'
        licenses.mkdir(parents=True, exist_ok=True)
        shutil.copy2(license_path, licenses / license_path.name)
    shutil.copy2(a.executable, runtime / 'rpcs3_uwp_gameplay.exe')
    linker_map = a.executable.with_suffix('.map')
    if linker_map.is_file():
        shutil.copy2(linker_map, runtime / 'rpcs3_uwp_gameplay.map')
    if a.runtime.is_file():
        with zipfile.ZipFile(a.runtime) as archive:
            for name in archive.namelist():
                clean = name.replace('\\', '/')
                if (clean.lower().endswith('.dll') and '/' not in clean) or clean.startswith(('Icons/', 'fonts/')):
                    destination = (runtime / clean).resolve()
                    if not destination.is_relative_to(runtime.resolve()):
                        raise RuntimeError('Unsafe runtime path')
                    if not clean.endswith('/'):
                        destination.parent.mkdir(parents=True, exist_ok=True)
                        destination.write_bytes(archive.read(name))
    else:
        for dll in a.runtime.glob('*.dll'):
            shutil.copy2(dll, runtime / dll.name)
        for folder in ('Icons', 'fonts'):
            source = a.runtime / folder
            if source.is_dir():
                shutil.copytree(source, runtime / folder)
    for name, value in [('firmware.path', str(a.firmware.resolve())), ('game.path', str(a.package.resolve())),
                        ('duration', str(a.seconds)), ('storage', 'local'), ('null_audio', ''),
                        ('startup-duration', str(a.startup_seconds)),
                        ('no_background_compile', ''), ('telemetry_no', '')]:
        (user / name).write_text(value)
    # A scripted pad is always connected. Initially leave the menu visible,
    # then request a start and move right. Screen captures establish the phase;
    # elapsed time alone does not establish gameplay.
    script = a.input_script.read_text() if a.input_script else (
        '60 start 150\n65 cross 150\n75 cross 150\n'
        '90 right 12000\n105 cross+right 300\n110 right 15000\n')
    (user / 'autopress').write_text(script)
    if a.recording_reset:
        (user / 'recording-reset-probe').write_text('1')
    if a.native_overlays:
        (user / 'native-overlays').write_text('1')
    if a.savestate_compatible:
        (user / 'savestate-compatible').write_text('1')
    if a.menu_script:
        (user / 'menu-actions').write_text(a.menu_script.read_text())
    if a.rsx_idle_sleep is not None:
        (user / 'rsx_idle_sleep').write_text(str(a.rsx_idle_sleep))
    if a.gpu_debug:
        (user / 'gpu_debug').write_text('1')
    if a.dump_shaders:
        (user / 'dump_shaders').write_text('1')
    if a.boot:
        (user / 'boot.path').write_text(str(a.boot.resolve()))
    report = dict(output=str(root), renderer='D3D12 native', installed_msix=False,
                  input='Scripted virtual pad only; no physical devices; private desktop',
                  firmware=dict(path=str(a.firmware.resolve()), sha256=digest(a.firmware)),
                  license_file=str(a.license.resolve()) if a.license else None,
                  game=dict(path=str(a.package.resolve()), sha256=digest(a.package)),
                  executable_sha256=digest(runtime / 'rpcs3_uwp_gameplay.exe'),
                  runtime_dlls={f.name:digest(f) for f in runtime.glob('*.dll')},
                  requested_seconds=a.seconds, rsx_idle_sleep_us=a.rsx_idle_sleep, phase_classification='UNVERIFIED',
                  startup_seconds=a.startup_seconds,
                  shader_dump=a.dump_shaders,
                  reused_from=str(a.reuse_run.resolve()) if a.reuse_run else None,
                  warm_cache_from=str(a.warm_cache_run.resolve()) if a.warm_cache_run else None,
                  scope='Standalone Windows core with offscreen readback; not installed UWP or Xbox')
    (root / 'summary.json').write_text(json.dumps(report, indent=2))
    print('GAMEPLAY_OUTPUT=' + str(root), flush=True)
    probe = run([sys.executable, Path(__file__).with_name('probe_isolation.py')], root, root / 'isolation.log', 15)
    if probe['exit_code'] or 'INPUT_ISOLATION_PASS' not in (root / 'isolation.log').read_text():
        raise RuntimeError('Private desktop isolation failed')
    old = os.environ.get('RPCS3_XBOX_TEST_ROOT')
    os.environ['RPCS3_XBOX_TEST_ROOT'] = str(user)
    try:
        command = [runtime / 'rpcs3_uwp_gameplay.exe']
        if a.debugger:
            debug_script = root / 'crash.cdb'
            debug_script.write_text('sxd av\ng\n.echo DIAGNOSTIC_EXCEPTION\n.exr -1\n.ecxr\n~* k\nlm\nq\n')
            command = [a.debugger, '-hd', '-cf', debug_script, *command]
        process = run(command, runtime, root / 'process.log', a.seconds + a.startup_seconds + 60, performance_qos=a.performance_qos)
    finally:
        if old is None:
            os.environ.pop('RPCS3_XBOX_TEST_ROOT', None)
        else:
            os.environ['RPCS3_XBOX_TEST_ROOT'] = old
    report['process'] = process
    report['controlled_stop_requested'] = (user / 'stop.request').is_file()
    report['firmware_version'] = (user / 'firmware.ready').read_text() if (user / 'firmware.ready').exists() else None
    report['title'] = (user / 'title.txt').read_text() if (user / 'title.txt').exists() else None
    report['failure'] = (user / 'failure.txt').read_text() if (user / 'failure.txt').exists() else None
    log = user / 'rpcs3/RPCS3.log'
    try:
        text = log.read_text(encoding='utf-8-sig', errors='replace') if log.exists() else ''
    except PermissionError:
        # A debugger exit can precede completion of job-tree termination.
        # Preserve the debugger evidence and still emit the failure report.
        text = ''
        report['log_read_error'] = 'Log still locked after process termination'

    report['renderer_errors'] = [line for line in text.splitlines() if 'FXC worker failed' in line or 'Thread terminated due to fatal error' in line]
    report['debugger_attached'] = bool(a.debugger)
    report['captures'] = [str(f.relative_to(root)) for f in sorted((user / 'frames').glob('*.png'))]
    report['capture_pixels'] = []
    for image_path in sorted((user / 'frames').glob('*.png')):
        with Image.open(image_path) as image:
            report['capture_pixels'].append(dict(path=str(image_path.relative_to(root)),
                nonblack=image.convert('RGB').getbbox() is not None))
    report['all_captures_black'] = bool(report['capture_pixels']) and not any(c['nonblack'] for c in report['capture_pixels'])
    samples = user / 'samples.csv'
    rows = list(csv.DictReader(samples.open())) if samples.exists() else []
    report['sample_count'] = len(rows)
    report['presented_frames'] = max((int(r['frames']) for r in rows), default=0)
    report['result'] = 'CAPTURED_UNCLASSIFIED' if process['exit_code'] == 0 and report['presented_frames'] and not report['renderer_errors'] and not a.debugger else 'FAILED'
    if report['all_captures_black']:
        report['result'] = 'FAILED_BLACK_FRAMES'
    (root / 'summary.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2), flush=True)
    return 0 if report['result'] == 'CAPTURED_UNCLASSIFIED' else 1


if __name__ == '__main__':
    with serialized_gameplay():
        raise SystemExit(main())
