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
        expected_spu='Mega' if name=='explicit_disable_wins' else 'Safe'
        if expected_spu=='Mega':
            (user/'rpcs3').mkdir()
            (user/'rpcs3/config.yml').write_text('Core:\n  SPU Block Size: Mega\n')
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
        snapshot_path=user/'snapshot-regression.json'
        snapshot=json.loads(snapshot_path.read_text()) if snapshot_path.exists() else {}
        snapshots_ok=(snapshot.get('sequence',0)>1 and snapshot.get('session_id',0)>0 and snapshot.get('written_at_ms',0)>0 and
                      snapshot.get('session_id')==failure.get('session_id') and
                      latest.get('session_id')!=failure.get('session_id') and
                      latest.get('graphics',{}).get('last_hresult')==0)
        resource_file = user / 'resource-state-regression.json'
        resource = json.loads(resource_file.read_text()) if resource_file.exists() else {}
        planes_file = user / 'resource-planes-regression.json'
        planes = json.loads(planes_file.read_text()) if planes_file.exists() else {}
        planes_ok = (planes.get('supported') and planes.get('corrected',0) >= 1 and
                     {e['subresource'] for e in planes.get('history',[])} >= {0,1,0xffffffff})
        support_file=user/'texture-format-support.json'
        support=json.loads(support_file.read_text()) if support_file.exists() else {}
        preflight_file=user/'resource-preflight-regression.json'
        preflight=json.loads(preflight_file.read_text()) if preflight_file.exists() else {}
        additional_ok=(support.get('result')=='PASS' and len(support.get('formats',[]))==27 and preflight.get('rejected')==12 and bool(preflight.get('validation_error')))
        resource_ok = (additional_ok and planes_ok and resource.get('supported') and resource.get('corrected', 0) >= 2 and resource.get('redundant', 0) >= 1 and
                       'PORTABLE_TEXTURE_FORMATS_PASS' in log and 'RESOURCE_TRANSITIONS_PASS' in log and 'FEEDBACK_SNAPSHOT_CACHE_PASS' in log and 'IMMUTABLE_RESOURCE_METADATA_PASS' in log and 'SAMPLER_BANK_REUSE_PASS' in log and 'DIRECT_VERTEX_STREAM_PASS' in log and 'TRACE_BUDGET_PASS' in log and 'RESOURCE_STATE_PREFLIGHT_PASS' in log and 'TEXTURE_FORMAT_SUPPORT_PASS' in log)
        passed = (resource_ok and snapshots_ok and failure_ok and diagnostic.get('diagnosis') == 'presenting' and diagnostic.get('output_width') == 1920 and process['exit_code'] == 0 and not process['timed_out'] and
                  result_file.exists() and result_file.read_text().strip() == 'PASS' and
                  (user / 'session.done').is_file() and
                  'NATIVE_PSO_LIBRARY_DISABLED_PASS' in log and
                  'MEMORY_BLIT_NATIVE_PASS' in log and
                  'ADJACENT_TILE_GPU_NATIVE_PASS' in log and
                  'RESIDENT_TRANSFER_NATIVE_PASS' in log and
                  'DEFERRED_BLIT_NATIVE_PASS' in log and
                  'SINGLE_PSO_CACHE_PASS' in log and
                  'STORAGE_MIGRATION_PASS' in log and
                  'HOST_FRAME_EXTENT_PASS' in log and
                  'RUNTIME_DIAGNOSTIC_PASS' in log and
                  'COMPILE_SCREEN_PARITY_PASS' in log and
                  'COMMAND_LIST_OWNERSHIP_PASS' in log and
                  'COMMAND_RECORDING_VALIDATION_PASS' in log and
                  'FINITE_VISIBILITY_FALLBACK_PASS' in log and
                  'NATIVE_LAZY_RECOVERY_PASS' in log and
                  'UWP: configured SPU block size: '+expected_spu in log and
                  'LATE_INDEX_REBIND_PASS' in log and
                  'MISSING_INDEX_NEGATIVE_CONTROL_PASS' in log and
                  'DIAGNOSTIC_REFRESH_PASS' in log and
                  'D3D12 PSO library: off' in log and
                  'D3D12 native pipeline library: disabled' in log and not artifacts)
        results.append(dict(name=name, result='PASS' if passed else 'FAIL', configured_spu_block_size=expected_spu, process=process,
                            texture_support=support, resource_preflight=preflight, resource_planes=planes, resource_transitions=resource, library_artifacts=artifacts, runtime_diagnostic=diagnostic, failure_report=failure, log=str(log_file)))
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
