"""Native PSO-disabled regression on a private desktop; never installs a package."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import uuid

from isolated_process import run


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, required=True)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve() / (datetime.datetime.now().strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:8])
    runtime = root / 'runtime'
    runtime.mkdir(parents=True)
    for dll in args.runtime.glob('*.dll'):
        shutil.copy2(dll, runtime / dll.name)
    executable = runtime / 'rpcs3_uwp_gameplay.exe'
    shutil.copy2(args.executable, executable)
    results = []
    for name, markers in [('default_off', []), ('explicit_disable_wins', ['pso_library', 'no_pso_library'])]:
        user = root / name
        user.mkdir()
        (user / 'storage').write_text('local')
        for marker in ['pso_library_check', 'null_audio', 'telemetry_no', 'stats_overlay_defaults', *markers]:
            (user / marker).write_text('')
        previous = os.environ.get('RPCS3_XBOX_TEST_ROOT')
        os.environ['RPCS3_XBOX_TEST_ROOT'] = str(user)
        try:
            process = run([executable], runtime, root / (name + '.log'), 90)
        finally:
            if previous is None:
                os.environ.pop('RPCS3_XBOX_TEST_ROOT', None)
            else:
                os.environ['RPCS3_XBOX_TEST_ROOT'] = previous
        result_file = user / 'pso_library_check.result'
        log_file = user / 'rpcs3/RPCS3.log'
        log = log_file.read_text(encoding='utf-8-sig', errors='replace') if log_file.exists() else ''
        artifacts = [str(path.relative_to(user)) for path in user.rglob('*')
                     if path.is_file() and (path.name.startswith('pso_library.') or path.name == 'pso_manifest.bin' or path.parent.name == 'pso_blobs')]
        diagnostic_file = user / 'diagnostic-regression.json'
        diagnostic = json.loads(diagnostic_file.read_text()) if diagnostic_file.exists() else {}
        report_file = user / 'report-regression.json'
        full_report = json.loads(report_file.read_text()) if report_file.exists() else {}
        failure_file = user / 'diagnostics/last-failure.json'
        failure = json.loads(failure_file.read_text()) if failure_file.exists() else {}
        latest_file = user / 'diagnostics/latest.json'
        latest = json.loads(latest_file.read_text()) if latest_file.exists() else {}
        failure_ok = (full_report.get('schema') == 2 and full_report.get('title_id') == 'NPUB30373' and
                      failure.get('graphics', {}).get('failure_source') == 'injected_device_loss' and
                      failure['graphics']['last_hresult'] == 0x887a0005 and
                      failure['graphics']['native_removed_reason'] == 0x887a0006 and
                      latest.get('schema') == 2 and 'DEVICE_FAILURE_REPORT_PASS' in log)
        passed = (failure_ok and diagnostic.get('diagnosis') == 'presenting' and diagnostic.get('output_width') == 1920 and process['exit_code'] == 0 and not process['timed_out'] and
                  result_file.exists() and result_file.read_text().strip() == 'PASS' and
                  (user / 'session.done').is_file() and
                  'NATIVE_PSO_LIBRARY_DISABLED_PASS' in log and
                  'SINGLE_PSO_CACHE_PASS' in log and
                  'STORAGE_MIGRATION_PASS' in log and
                  'HOST_FRAME_EXTENT_PASS' in log and
                  'RUNTIME_DIAGNOSTIC_PASS' in log and
                  'COMPILE_SCREEN_PARITY_PASS' in log and
                  'D3D12 PSO library: off' in log and
                  'D3D12 native pipeline library: disabled' in log and not artifacts)
        results.append(dict(name=name, result='PASS' if passed else 'FAIL', process=process,
                            library_artifacts=artifacts, runtime_diagnostic=diagnostic, failure_report=failure, log=str(log_file)))
    report = dict(result='PASS' if all(r['result'] == 'PASS' for r in results) else 'FAIL',
                  executable_sha256=hashlib.sha256(executable.read_bytes()).hexdigest(),
                  installed=False, certificate_store_modified=False,
                  scope='Windows native D3D12 component; not Xbox hardware or packaged UWP activation',
                  input='Private desktop and owned job; no user input polling or injection', tests=results)
    (root / 'summary.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))
    print('REPORT=' + str(root / 'summary.json'))
    return 0 if report['result'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(main())
