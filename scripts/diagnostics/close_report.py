"""Check D3D12 Close and session JSON regressions after an isolated gameplay run."""
import argparse,json
from pathlib import Path

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--run',type=Path,required=True);a=p.parse_args()
    root=a.run.resolve();user=root/'user';summary=json.loads((root/'summary.json').read_text())
    if 'process' not in summary:raise SystemExit('Wait for gameplay.py to finish.')
    latest=json.loads((user/'diagnostics/latest.json').read_text())
    session_path=user/f"diagnostics/session-{latest['session_id']}.json"
    session=json.loads(session_path.read_text())
    log=(user/'rpcs3/RPCS3.log').read_text(encoding='utf-8-sig',errors='replace')
    checks=dict(process=summary['process']['exit_code']==0 and not summary['process']['timed_out'],
        no_renderer_error=not summary['renderer_errors'] and not summary.get('failure'),
        frames=summary['presented_frames']>1000,session_identity=latest['session_id']>0 and session==latest,
        refreshed=latest['sequence']>1,healthy=latest['graphics']['last_hresult']==0,
        close_context=latest['graphics']['close_context']!='none',
        no_close_failure='D3D12 Close failed:' not in log,
        no_unexpected_failure_snapshot=not (user/'diagnostics/last-failure.json').exists(),
        verified_writes='Diagnostic verification failed:' not in log and 'Diagnostic replacement failed:' not in log)
    result=dict(result='PASS' if all(checks.values()) else 'FAIL',checks=checks,presented_frames=summary['presented_frames'],
        session_id=latest['session_id'],sequence=latest['sequence'],close_context=latest['graphics']['close_context'],
        installed=False,input_isolated=True,scope='Windows native D3D12; Xbox hardware validation remains required')
    path=root/'close-review.json';path.write_text(json.dumps(result,indent=2));print(result['result'],path,checks)
    return 0 if result['result']=='PASS' else 1
if __name__=='__main__':raise SystemExit(main())
