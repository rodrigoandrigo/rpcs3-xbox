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
from asset_cache import restore as restore_assets, publish as publish_assets


_digests = {}

def with_setting(config, section, name, value):
    entry = '  ' + name + ': ' + str(value)
    pattern = r'^  ' + re.escape(name) + r':.*$'
    if re.search(pattern, config, re.M):
        return re.sub(pattern, lambda m: entry, config, flags=re.M)
    section_pattern=r'^'+re.escape(section)+r':[ \t]*$'
    if re.search(section_pattern, config, re.M):
        return re.sub(section_pattern, lambda m: section+':\n' + entry, config, count=1, flags=re.M)
    return section+':\n' + entry + '\n' + config


def with_core_setting(config,name,value):
    return with_setting(config,'Core',name,value)


def with_ppu_trap_stub(config, value):
    if not -64 <= value <= 64:
        raise ValueError('PPU trap stub must be between -64 and 64')
    return with_core_setting(config, 'Stub PPU Traps', value)


def digest(path):
    path=Path(path).resolve();before=path.stat();key=(str(path),before.st_size,before.st_mtime_ns)
    if key in _digests:return _digests[key]
    with path.open('rb') as stream:
        value=hashlib.file_digest(stream,'sha256').hexdigest()
    after=path.stat()
    if (before.st_size,before.st_mtime_ns)!=(after.st_size,after.st_mtime_ns):
        raise RuntimeError('Input changed while hashing: '+str(path))
    _digests[key]=value
    return value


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
    p.add_argument('--patch-file', type=Path, help='RPCS3 patch YAML copied only into the isolated profile')
    p.add_argument('--patch-config', type=Path, help='Explicit enabled-patch configuration for the isolated profile')
    p.add_argument('--executable', required=True, type=Path)
    p.add_argument('--runtime', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--seconds', type=int, default=180)
    p.add_argument('--startup-seconds', type=int, default=600, help='Separate first-boot/LLVM preparation budget')
    p.add_argument('--input-script', type=Path)
    p.add_argument('--menu-script', type=Path, help='Timed emulator menu actions on the owned emulator thread')
    p.add_argument('--savestate-compatible', action='store_true')
    p.add_argument('--native-overlays', action='store_true')
    p.add_argument('--gpu-presentation', action='store_true', help='Exercise the real shared D3D12/D3D11 GPU host, with pixel readback only for diagnostic captures')
    p.add_argument('--recording-reset', action='store_true')
    p.add_argument('--profile-renderer',action='store_true')
    p.add_argument('--ppu-trap-stub',type=int,choices=range(-64,65),metavar='-64..64',help='Compatibility experiment confined to this isolated profile')
    p.add_argument('--spu-block-size',choices=['safe','mega','giga'],help='SPU compatibility experiment in the isolated profile')
    p.add_argument('--spu-decoder',choices=['llvm','asmjit','interpreter'],default='llvm',help='Isolated CPU control to distinguish SPU compiler errors from renderer waits')
    p.add_argument('--accurate-rsx-reservations',action='store_true',help='Isolated memory-coherence control; does not alter the application defaults')
    p.add_argument('--accurate-spu-dma',action='store_true',help='Isolated DMA ordering control; does not alter application defaults')
    p.add_argument('--disable-zcull-queries',action='store_true',help='Isolated report-completion control; not a gameplay correctness workaround')
    p.add_argument('--audio',choices=['null','xaudio2'],default='null',help='XAudio2 control uses emulator volume zero; system volume is untouched')
    p.add_argument('--renderer',choices=['d3d12','vulkan','null'],default='d3d12',help='Diagnostic backend selection; normal benchmark is native D3D12')
    p.add_argument('--vulkan-driver',type=Path,help='Existing desktop ICD for an isolated Vulkan control; never packaged')
    p.add_argument('--no-vertex-window',action='store_true',help='Diagnostic A/B: preserve full vertex prefix uploads')
    p.add_argument('--vertex-upload',choices=['auto','direct','copy'],default='auto',help='Native dynamic vertex path; explicit modes are diagnostic A/B overrides')
    p.add_argument('--reuse-run', type=Path)
    p.add_argument('--asset-cache', type=Path, default=Path(__file__).resolve().parents[2] / 'build-native-d3d12/test-assets', help='Automatic content-addressed firmware/game extraction cache')
    p.add_argument('--warm-cache-run', type=Path)
    p.add_argument('--cold-spu-cache', action='store_true', help='Control run: reuse PPU/shader caches while rebuilding SPU blocks')
    p.add_argument('--debugger', type=Path)
    p.add_argument('--build-command', type=Path)
    p.add_argument('--gpu-debug', action='store_true')
    p.add_argument('--dump-shaders', action='store_true')
    p.add_argument('--performance-qos', action='store_true')
    p.add_argument('--rsx-idle-sleep', type=int, choices=range(0,2001), metavar='0..2000')
    p.add_argument('--boot', type=Path)
    a = p.parse_args()
    if bool(a.patch_file)!=bool(a.patch_config):
        p.error('--patch-file and --patch-config must be supplied together')
    if a.vulkan_driver and (a.renderer!='vulkan' or not a.vulkan_driver.is_file()):
        p.error('--vulkan-driver requires --renderer vulkan and an existing ICD file')
    if not 15 <= a.seconds <= 7200 or not 15 <= a.startup_seconds <= 7200:
        p.error('Run and startup budgets must be between 15 and 7200 seconds')
    root = a.output.resolve() / (datetime.datetime.now().strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:8])
    runtime, user = root / 'runtime', root / 'user'
    runtime.mkdir(parents=True)
    user.mkdir()
    if a.build_command:
        build_path=str(a.build_command.resolve())
        if any(c in build_path for c in '%"\r\n'):
            raise ValueError('Unsupported character in build command path')
        build_script=root/'build-utf8.cmd'
        build_script.write_text('@echo off\nchcp 65001 >nul\nif errorlevel 1 exit /b 1\ncall "'+build_path+'"\nexit /b %errorlevel%\n')
        built = run(['cmd.exe', '/d', '/c', build_script], Path(__file__).resolve().parents[2], root / 'build.log', 900, new_console=True, background=True)
        if built['exit_code'] or built['timed_out']:
            raise RuntimeError('Gameplay harness build failed: ' + str(root / 'build.log'))
    for name in ['firmware', 'package', 'executable']:
        path = getattr(a, name).resolve()
        if not path.is_file():
            raise RuntimeError('Missing ' + name + ': ' + str(path))
    asset_ids = {'firmware': digest(a.firmware), 'game': digest(a.package)}
    asset_status = {}
    if a.reuse_run:
        previous = json.loads((a.reuse_run / 'summary.json').read_text())
        if previous['firmware']['sha256'] != digest(a.firmware) or previous['game']['sha256'] != digest(a.package):
            raise RuntimeError('Reuse source must have the same firmware and PKG')
        reuse_profile = a.reuse_run / 'user/rpcs3'
        def ignore_profile(directory, names):
            ignored = [n for n in names if n.startswith('RPCS3') and '.log' in n]
            if a.warm_cache_run and Path(directory) == reuse_profile:
                ignored += [n for n in names if n == 'cache']
            return ignored
        # A supplied warm cache replaces this subtree below. Do not copy thousands
        # of obsolete LLVM objects only to overwrite them in a second pass.
        shutil.copytree(reuse_profile, user / 'rpcs3', ignore=ignore_profile)
        shutil.copy2(a.reuse_run / 'user/firmware.ready', user / 'firmware.ready')
        # Bootstrap the automatic cache from an explicitly selected old run.
        for kind, identity in asset_ids.items():
            publish_assets(a.asset_cache, kind, identity, a.reuse_run / 'user')
    for kind, identity in asset_ids.items():
        if a.reuse_run:
            asset_status[kind] = 'explicit-reuse-run'
        else:
            asset_status[kind] = 'reused' if restore_assets(a.asset_cache, kind, identity, user) else 'extract-once'
        print('ASSET_' + kind.upper() + '=' + asset_status[kind], flush=True)
    if a.warm_cache_run:
        warmed = json.loads((a.warm_cache_run / 'summary.json').read_text())
        if warmed['firmware']['sha256'] != digest(a.firmware) or warmed['game']['sha256'] != digest(a.package):
            raise RuntimeError('Warm cache source must match firmware and PKG')
        def ignore_warm(directory, names):
            return [n for n in names if n.startswith('spu') or n.startswith('SPU')] if a.cold_spu_cache else []
        shutil.copytree(a.warm_cache_run / 'user/rpcs3/cache', user / 'rpcs3/cache', dirs_exist_ok=True, ignore=ignore_warm)
    if a.cold_spu_cache and a.reuse_run and not a.warm_cache_run:
        p.error('--cold-spu-cache with --reuse-run requires --warm-cache-run to replace the copied cache')
    if a.ppu_trap_stub is not None:
        cfg=user/'rpcs3/config.yml';cfg.parent.mkdir(parents=True,exist_ok=True)
        config=cfg.read_text(encoding='utf-8-sig') if cfg.exists() else 'Core:\n'
        cfg.write_text(with_ppu_trap_stub(config,a.ppu_trap_stub),encoding='utf-8')
    if a.accurate_rsx_reservations:
        cfg=user/'rpcs3/config.yml';cfg.parent.mkdir(parents=True,exist_ok=True)
        config=cfg.read_text(encoding='utf-8-sig') if cfg.exists() else 'Core:\n'
        cfg.write_text(with_core_setting(config,'Accurate RSX reservation access','true'),encoding='utf-8')
    if a.accurate_spu_dma:
        cfg=user/'rpcs3/config.yml';cfg.parent.mkdir(parents=True,exist_ok=True)
        config=cfg.read_text(encoding='utf-8-sig') if cfg.exists() else 'Core:\n'
        cfg.write_text(with_core_setting(config,'Accurate SPU DMA','true'),encoding='utf-8')
    if a.disable_zcull_queries:
        cfg=user/'rpcs3/config.yml';cfg.parent.mkdir(parents=True,exist_ok=True)
        config=cfg.read_text(encoding='utf-8-sig') if cfg.exists() else 'Video:\n'
        cfg.write_text(with_setting(config,'Video','Disable ZCull Occlusion Queries','true'),encoding='utf-8')
    if a.license:
        license_path = a.license.resolve()
        if not re.fullmatch(r'[A-Za-z0-9_-]+\.rap', license_path.name) or license_path.stat().st_size != 16:
            raise RuntimeError('Expected a named 16-byte .rap license file')
        licenses = user / 'rpcs3/dev_hdd0/home/00000001/exdata'
        licenses.mkdir(parents=True, exist_ok=True)
        shutil.copy2(license_path, licenses / license_path.name)
    if a.patch_file:
        patches=user/'rpcs3/patches';patches.mkdir(parents=True,exist_ok=True)
        shutil.copy2(a.patch_file,patches/'imported_patch.yml')
        shutil.copy2(a.patch_config,user/'rpcs3/patch_config.yml')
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
    if a.vertex_upload != 'auto':
        (user / ('vertex-'+a.vertex_upload)).write_text('1')
    if a.spu_block_size:
        (user/'spu-block-size').write_text(a.spu_block_size)
    if a.spu_decoder!='llvm':
        (user/('spu_asmjit' if a.spu_decoder=='asmjit' else 'spu_interpreter')).write_text('1')
    if a.audio=='xaudio2':
        (user/'audio-xaudio2').write_text('1')
    if a.vulkan_driver:
        (user/'vulkan-driver.path').write_text(str(a.vulkan_driver.resolve()))
    if a.renderer!='d3d12':
        (user/('vulkan_renderer' if a.renderer=='vulkan' else 'null_renderer')).write_text('1')
    if a.no_vertex_window:
        (user/'vertex-window-off').write_text('1')
    if a.profile_renderer:
        (user / 'profile-renderer').write_text('1')
    if a.recording_reset:
        (user / 'recording-reset-probe').write_text('1')
    if a.native_overlays:
        (user / 'native-overlays').write_text('1')
    if a.gpu_presentation:
        (user / 'gpu-presentation').write_text('1')
    if a.savestate_compatible:
        (user / 'savestate-compatible').write_text('1')
    if a.menu_script:
        (user / 'menu-actions').write_text(a.menu_script.read_text())
        (user / 'menu-effects').write_text('1')
    if a.rsx_idle_sleep is not None:
        (user / 'rsx_idle_sleep').write_text(str(a.rsx_idle_sleep))
    if a.gpu_debug:
        (user / 'gpu_debug').write_text('1')
    if a.dump_shaders:
        (user / 'dump_shaders').write_text('1')
    if a.boot:
        (user / 'boot.path').write_text(str(a.boot.resolve()))
    report = dict(output=str(root), renderer={'d3d12':'D3D12 native','vulkan':'Vulkan diagnostic','null':'Null diagnostic'}[a.renderer],ppu_trap_stub=a.ppu_trap_stub, installed_msix=False, vertex_upload_policy=a.vertex_upload,vertex_window_policy='full-range' if a.no_vertex_window else 'compact-safe',
                  input='Scripted virtual pad only; no physical devices; private desktop',
                  firmware=dict(path=str(a.firmware.resolve()), sha256=digest(a.firmware)),
                  license_file=str(a.license.resolve()) if a.license else None,
                  game_patch=dict(path=str(a.patch_file.resolve()),sha256=digest(a.patch_file),config_path=str(a.patch_config.resolve()),config_sha256=digest(a.patch_config)) if a.patch_file else None,
                  game=dict(path=str(a.package.resolve()), sha256=digest(a.package)),
                  executable_sha256=digest(runtime / 'rpcs3_uwp_gameplay.exe'),
                  runtime_dlls={f.name:digest(f) for f in runtime.glob('*.dll')},
                  requested_seconds=a.seconds, spu_decoder=a.spu_decoder, accurate_spu_dma_requested=a.accurate_spu_dma, disable_zcull_queries_requested=a.disable_zcull_queries, accurate_rsx_reservations_requested=a.accurate_rsx_reservations, rsx_idle_sleep_us=a.rsx_idle_sleep, phase_classification='UNVERIFIED',
                  startup_seconds=a.startup_seconds,
                  shader_dump=a.dump_shaders,
                  reused_from=str(a.reuse_run.resolve()) if a.reuse_run else None,
                  warm_cache_from=str(a.warm_cache_run.resolve()) if a.warm_cache_run else None,
                  cold_spu_cache=a.cold_spu_cache,
                  asset_cache=dict(path=str(a.asset_cache.resolve()), assets=asset_status),
                  scope=('Standalone Windows core with GPU-to-GPU presentation; diagnostic captures use readback' if a.gpu_presentation else 'Standalone Windows core with offscreen readback') + '; not installed UWP or Xbox')
    (root / 'summary.json').write_text(json.dumps(report, indent=2))
    print('GAMEPLAY_OUTPUT=' + str(root), flush=True)
    probe = run([sys.executable, Path(__file__).with_name('probe_isolation.py')], root, root / 'isolation.log', 15)
    report['isolation_probe'] = probe
    (root / 'summary.json').write_text(json.dumps(report, indent=2))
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
    for kind, identity in asset_ids.items():
        report['asset_cache'].setdefault('published', {})[kind] = publish_assets(a.asset_cache, kind, identity, user)
    report['controlled_stop_requested'] = (user / 'stop.request').is_file()
    report['firmware_version'] = (user / 'firmware.ready').read_text() if (user / 'firmware.ready').exists() else None
    report['title'] = (user / 'title.txt').read_text(encoding='utf-8-sig') if (user / 'title.txt').exists() else None
    report['failure'] = (user / 'failure.txt').read_text(encoding='utf-8-sig',errors='replace') if (user / 'failure.txt').exists() else None
    native_log=user/'native-crash.txt'
    report['native_fault_log_bytes']=native_log.stat().st_size if native_log.is_file() else 0
    report['native_fault_log']=str(native_log.relative_to(root)) if report['native_fault_log_bytes'] else None
    report['native_access_violation']=process['exit_code']==0xc0000005
    log = user / 'rpcs3/RPCS3.log'
    try:
        text = log.read_text(encoding='utf-8-sig', errors='replace') if log.exists() else ''
    except PermissionError:
        # A debugger exit can precede completion of job-tree termination.
        # Preserve the debugger evidence and still emit the failure report.
        text = ''
        report['log_read_error'] = 'Log still locked after process termination'

    report['ppu_trap_stubs'] = sum('PPU Trap: Stubbing' in line for line in text.splitlines())
    backend_file=user/'renderer.backend'
    report['renderer_requested']=a.renderer
    report['vulkan_driver']=dict(path=str(a.vulkan_driver.resolve()),sha256=digest(a.vulkan_driver)) if a.vulkan_driver else None
    report['renderer_confirmed']=backend_file.read_text().strip() if backend_file.exists() else None
    report['renderer_matches_request']=report['renderer_confirmed']==a.renderer
    block_file=user/'spu-block-size.actual'
    report['spu_block_size_requested']=a.spu_block_size
    report['spu_block_size']=block_file.read_text().strip() if block_file.exists() else None
    audio_file=user/'audio.backend'
    report['audio_backend']=audio_file.read_text().strip() if audio_file.exists() else None
    report['intrusive_diagnostics']=(user/'cpu-snapshot.json').is_file()
    # Keep the historical field for report consumers, including fatal guest VM
    # faults that pause emulation without a SIG "Thread terminated" line.
    report['renderer_errors'] = [line for line in text.splitlines() if 'FXC worker failed' in line or 'Thread terminated due to fatal error' in line or 'VM: Access violation' in line]
    report['debugger_attached'] = bool(a.debugger) or (root/'debugger-snapshot.json').is_file()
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
    report['result'] = 'CAPTURED_UNCLASSIFIED' if process['exit_code'] == 0 and report['presented_frames'] and not report['renderer_errors'] and not report['debugger_attached'] and not report['intrusive_diagnostics'] and report['renderer_matches_request'] else 'FAILED'
    if report['all_captures_black']:
        report['result'] = 'FAILED_BLACK_FRAMES'
    (root / 'summary.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2), flush=True)
    return 0 if report['result'] == 'CAPTURED_UNCLASSIFIED' else 1


if __name__ == '__main__':
    with serialized_gameplay():
        raise SystemExit(main())
