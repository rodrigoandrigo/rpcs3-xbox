"""Non-installing RPCS3 Xbox diagnostics. Invoked by Testar-Rpcs3Xbox.ps1."""
import argparse
import base64
import datetime
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import struct
import sys
import uuid
import xml.etree.ElementTree as ET
import zipfile

from isolated_process import run

ROOT = Path(__file__).resolve().parents[2]
NS = {'m': 'http://schemas.microsoft.com/appx/manifest/foundation/windows10'}
BLOCK_NS = '{http://schemas.microsoft.com/appx/2010/blockmap}'


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def read_log(path):
    return Path(path).read_text(encoding='utf-8-sig', errors='replace')


def unpack_and_verify(package, layout):
    with zipfile.ZipFile(package) as archive:
        names = archive.namelist()
        normalized = [n.replace('\\', '/') for n in names]
        require(len(set(n.lower() for n in normalized)) == len(names), 'Duplicate package paths')
        for original, name in zip(names, normalized):
            path = PurePosixPath(name)
            require(not path.is_absolute() and '..' not in path.parts and ':' not in name,
                    'Unsafe package path: ' + name)
            target = layout.joinpath(*path.parts)
            require(target.resolve().is_relative_to(layout.resolve()), 'Package path escapes layout')
            if name.endswith('/'):
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(original) as source, target.open('wb') as destination:
                    shutil.copyfileobj(source, destination)
        blockmap = ET.fromstring(archive.read('AppxBlockMap.xml'))
        require(blockmap.get('HashMethod') == 'http://www.w3.org/2001/04/xmlenc#sha256', 'Unsupported block hash')
        indexed, blocks = set(), 0
        for entry in blockmap:
            name = entry.get('Name').replace('\\', '/')
            require(name.lower() not in indexed, 'Duplicate block-map file')
            indexed.add(name.lower())
            data = (layout / name).read_bytes()
            require(len(data) == int(entry.get('Size')), 'Size mismatch: ' + name)
            entries = entry.findall(BLOCK_NS + 'Block')
            require(len(entries) == (len(data) + 65535) // 65536, 'Incomplete block map: ' + name)
            for i, block in enumerate(entries):
                actual = base64.b64encode(hashlib.sha256(data[i*65536:(i+1)*65536]).digest()).decode()
                require(actual == block.get('Hash'), 'Block hash mismatch: ' + name)
                blocks += 1
        exempt = {'appxsignature.p7x', 'appxblockmap.xml', '[content_types].xml', 'appxmetadata/codeintegrity.cat'}
        require({n.lower() for n in normalized if not n.endswith('/')} - exempt == indexed,
                'Unindexed payload files in package')
    manifest = ET.parse(layout / 'AppxManifest.xml')
    require(not manifest.findall('.//m:PackageDependency', NS), 'External framework package dependency')
    identity = manifest.find('m:Identity', NS)
    require(identity.get('ProcessorArchitecture') == 'x64', 'Expected x64 package')
    required = ['rpcs3_uwp.exe', 'Microsoft.UI.Xaml.dll',
                'resources.pri', 'd3dcompiler_47.dll', 'msvcp140_app.dll', 'vcruntime140_app.dll',
                'vulkan_dzn.dll', 'dxcompiler.dll', 'dxil.dll']
    require(all((layout / name).is_file() for name in required), 'Missing bundled runtime files')
    require(not (layout / 'rpcs3_uwp_importcheck.exe').exists(), 'Diagnostic executable must not be packaged')
    classes = [n.get('ActivatableClassId', '') for n in manifest.iter()]
    require('Microsoft.UI.Xaml.Controls.XamlControlsResources' in classes, 'WinUI activation missing')
    require(not any(n.endswith(('FrameworkPackageDetector', 'CBSPackageDetector')) for n in classes),
            'WinUI framework detector is incompatible with app-local resources')
    return dict(version=identity.get('Version'), publisher=identity.get('Publisher'),
                sha256=sha(package), bytes=package.stat().st_size, blocks_verified=blocks,
                bundled_runtimes=required)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--package', required=True, type=Path)
    p.add_argument('--certificate', required=True, type=Path)
    p.add_argument('--build', required=True, type=Path)
    p.add_argument('--components', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--powershell', required=True)
    p.add_argument('--cdb')
    p.add_argument('--vcvars')
    p.add_argument('--cmake')
    p.add_argument('--ninja')
    p.add_argument('--skip-build', action='store_true')
    p.add_argument('--mode', choices=['All', 'Package', 'Startup', 'Components'], default='All')
    p.add_argument('--repetitions', type=int, default=2)
    p.add_argument('--timeout', type=int, default=120)
    p.add_argument('--build-timeout', type=int, default=900)
    a = p.parse_args()
    require(struct.calcsize('P') == 8, 'Use x64 Python')
    out = a.output.resolve() / (datetime.datetime.now().strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:8])
    out.mkdir(parents=True)
    layout = out / 'layout'
    layout.mkdir()
    report = dict(started_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(), mode=a.mode,
                  output=str(out), cases=[], installed=False, certificate_store_modified=False,
                  input='Private desktop; no input injection, input hooks or desktop switching',
                  not_validated=['Packaged UWP/XAML activation', 'Dozen device creation in UWP',
                                 'PS3 game execution', 'Xbox hardware', 'Performance'])
    print('OUTPUT=' + str(out), flush=True)

    def case(name, action):
        print('RUN ' + name, flush=True)
        try:
            details = action()
            row = dict(name=name, result='PASS', details=details)
        except Exception as error:
            row = dict(name=name, result='FAIL', error=str(error))
        report['cases'].append(row)
        print(row['result'] + ' ' + name + (': ' + row['error'] if 'error' in row else ''), flush=True)
        (out / 'summary.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        return row['result'] == 'PASS'

    def execute(name, argv, cwd, marker=None, timeout=None):
        result = run(argv, cwd, out / (name + '.log'), timeout or a.timeout)
        require(not result['timed_out'], name + ' timed out; owned process tree terminated')
        require(result['exit_code'] == 0, name + ' exit code ' + str(result['exit_code']) + '; see ' + result['log'])
        if marker:
            require(marker in read_log(result['log']), name + ': expected success marker not found')
        return result

    isolation_ok = case('input_isolation', lambda: execute('input_isolation',
        [sys.executable, Path(__file__).with_name('probe_isolation.py')], out, 'INPUT_ISOLATION_PASS'))
    if not isolation_ok:
        report['result'] = 'FAIL'
        report['finished_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        (out / 'summary.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        print('RPCS3_XBOX_DIAGNOSTIC_FAIL: isolation unavailable; no app tests started', flush=True)
        return 1
    package_ok = False
    if a.mode in ('All', 'Package', 'Startup'):
        package_ok = case('package_content', lambda: unpack_and_verify(a.package.resolve(), layout))
        def signature():
            require(a.certificate.suffix.lower() == '.cer', 'Supply a public .cer certificate, not a private key')
            result = execute('signature', [a.powershell, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                Path(__file__).with_name('verify_signature.ps1'), '-PackagePath', a.package.resolve(),
                '-CertificatePath', a.certificate.resolve(), '-OutputPath', out / 'signature.json'], out,
                'MSIX_CMS_SIGNATURE_PASS')
            result['certificate'] = json.loads(read_log(out / 'signature.json'))
            # Bind payload validation to the signed block map, not merely to
            # an internally consistent but replaceable AppxBlockMap.xml.
            signed = base64.b64decode(result['certificate'].pop('signed_content_base64'))
            start = signed.find(b'APPXAXPC')
            require(start >= 0, 'Missing signed APPX digest table')
            table = signed[start + 4:]
            require(len(table) % 36 == 0, 'Invalid APPX digest table')
            digests = {table[i:i+4]: table[i+4:i+36] for i in range(0, len(table), 36)}
            with zipfile.ZipFile(a.package) as archive:
                for tag, name in [(b'AXBM', 'AppxBlockMap.xml'), (b'AXCT', '[Content_Types].xml'),
                                  (b'AXCI', 'AppxMetadata/CodeIntegrity.cat')]:
                    if tag in digests:
                        require(hashlib.sha256(archive.read(name)).digest() == digests[tag],
                                'Signed metadata digest mismatch: ' + name)
                    else:
                        require(tag == b'AXCI' and name not in archive.namelist(), 'Missing signed digest: ' + name)
                manifest = ET.fromstring(archive.read('AppxManifest.xml'))
                require(manifest.find('m:Identity', NS).get('Publisher') == result['certificate']['subject'],
                        'Manifest Publisher differs from signing certificate')
            result['signed_payload_metadata_verified'] = True
            return result
        signature_ok = case('package_signature', signature)
        if package_ok:
            case('pe_imports', lambda: execute('pe_imports', [sys.executable,
                 ROOT / 'uwp/package/audit_layout.py', layout], out, 'UWP_STATIC_IMPORTS_PASS'))
        if a.mode in ('All', 'Startup'):
            def startup():
                require(package_ok and signature_ok, 'Package validation must pass before executing it')
                require(a.cdb and Path(a.cdb).is_file(), 'CDB was not found; supply -CdbPath')
                original = a.build.resolve() / 'bin/rpcs3_uwp.exe'
                require(sha(original) == sha(layout / 'rpcs3_uwp.exe'), 'Package does not match the build executable')
                map_text = (a.build / 'bin/rpcs3_uwp.map').read_text()
                data = original.read_bytes()
                pe = struct.unpack_from('<I', data, 0x3c)[0]
                stamp = struct.unpack_from('<I', data, pe + 8)[0]
                require(stamp == int(re.search(r'Timestamp is ([0-9a-fA-F]+)', map_text)[1], 16), 'Stale linker map')
                base = int(re.search(r'Preferred load address is ([0-9a-fA-F]+)', map_text)[1], 16)
                entry = int(re.search(r'\bwWinMain\s+([0-9a-fA-F]+)', map_text)[1], 16) - base
                require(0 < entry < struct.unpack_from('<I', data, pe + 24 + 56)[0], 'Invalid wWinMain RVA')
                require(all(n in map_text for n in ('D3D12GSRender', 'VKGSRender')), 'Both backends must be linked')
                command = out / 'startup.cdb'
                command.write_text(f'bp rpcs3_uwp+0x{entry:x}\ng\n'
                    f'.if (@rip == rpcs3_uwp+0x{entry:x}) {{.echo RPCS3_STARTUP_PASS}} '
                    '.else {.echo RPCS3_STARTUP_FAIL}\nk\nq\n')
                results = []
                for i in range(a.repetitions):
                    name = 'startup-' + str(i + 1)
                    detail = execute(name, [a.cdb, '-cf', command, layout / 'rpcs3_uwp.exe'], layout)
                    # Match a standalone marker, not the debugger's echoed command.
                    require(re.search(r'^RPCS3_STARTUP_PASS\s*$', read_log(detail['log']), re.M), 'Did not reach wWinMain')
                    results.append(detail)
                return dict(scope='Full executable static initialization only; stopped before UI/input', runs=results)
            case('application_startup', startup)

    if a.mode in ('All', 'Components'):
        def build_components():
            require(a.vcvars and a.cmake and a.ninja, 'VS C++, CMake and Ninja are required (or use -SkipBuild)')
            paths = [a.vcvars, a.cmake, a.ninja, str(a.components.resolve()), str(ROOT)]
            require(not any(any(c in v for c in '%\r\n') for v in paths), 'Unsupported character in build path')
            command = out / 'build-components.cmd'
            command.write_text('@echo off\ncall "' + a.vcvars + '" >nul\n'
                'if errorlevel 1 exit /b %errorlevel%\n'
                f'"{a.cmake}" -S "{ROOT / "uwp/d3d12-check"}" -B "{a.components.resolve()}" -G Ninja '
                f'-DCMAKE_MAKE_PROGRAM="{a.ninja}" -DCMAKE_BUILD_TYPE=Release\n'
                'if errorlevel 1 exit /b %errorlevel%\n'
                f'"{a.cmake}" --build "{a.components.resolve()}" --parallel 4\nexit /b %errorlevel%\n')
            return execute('build_components', ['cmd.exe', '/d', '/c', command], ROOT, timeout=a.build_timeout)
        build_ok = a.skip_build or case('build_components', build_components)
        for exe, marker in [('d3d12_presentation_test', 'D3D12_PRESENTATION_PASS'),
                            ('d3d12_masked_clear_test', 'D3D12_MASKED_CLEAR_PASS'),
                            ('d3d12_depth_alias_test', 'D3D12_DEPTH_ALIAS_PASS'),
                            ('d3d12_texel_conversion_test', 'D3D12_TEXEL_CONVERSION_PASS'),
                            ('d3d12_shader_constructor_test', 'D3D12_SHADER_CONSTRUCTOR_PASS'),
                            ('uwp_lazy_thunk_test', 'UWP_LAZY_THUNK_PASS'),
                            ('d3d12_guest_pages_test', 'D3D12_GUEST_PAGES_PASS'),
                            ('uwp_idle_timer_test', 'UWP_IDLE_TIMER_PASS'),
                            ('d3d12_streaming_upload_test', 'D3D12_STREAMING_UPLOAD_PASS'),
                            ('uwp_performance_policy_test', 'UWP_PERFORMANCE_POLICY_PASS')]:
            def component(exe=exe, marker=marker):
                require(build_ok, 'Component build failed')
                binary = a.components.resolve() / (exe + '.exe')
                require(binary.is_file(), 'Missing test executable: ' + str(binary))
                results = [execute(exe + '-' + str(i+1), [binary], out, marker) for i in range(a.repetitions)]
                return dict(executable_sha256=sha(binary), runs=results)
            case(exe, component)
    report['result'] = 'PASS' if all(c['result'] == 'PASS' for c in report['cases']) else 'FAIL'
    report['finished_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    (out / 'summary.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print('RPCS3_XBOX_DIAGNOSTIC_' + report['result'], flush=True)
    print('REPORT=' + str(out / 'summary.json'), flush=True)
    return 0 if report['result'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(main())
