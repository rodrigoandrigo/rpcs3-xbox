"""Validate recording traces and a forced mid-upload reset after isolated gameplay."""
import argparse,json,re
from pathlib import Path

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--run',type=Path,required=True);a=p.parse_args()
    root=a.run.resolve();user=root/'user'
    base=json.loads((root/'close-review.json').read_text())
    log=(user/'rpcs3/RPCS3.log').read_text(encoding='utf-8-sig',errors='replace')
    snapshots=[]
    for line in log.splitlines():
        if 'D3D12 diagnostic: ' in line:
            snapshots.append(json.loads(line.split('D3D12 diagnostic: ',1)[1]))
    draws=[];complete_banks=0
    for snapshot in snapshots:
        commands=snapshot['graphics']['command_trace'].get('commands',[])
        for c in commands:
            if c['api'] in ('DrawInstanced','DrawIndexedInstanced'):draws.append(c)
        slots={c['args'][0] for c in commands if c['api']=='TextureDescriptor'}
        complete_banks+=slots==set(range(20))
        assert len(commands)<=128 and all(len(c['args'])==4 for c in commands)
    checks=dict(base=base['result']=='PASS',forced_reset='RECORDING_UPLOAD_RESET_PROBE:' in log,
        snapshots=len(snapshots)>3,complete_texture_banks=complete_banks>0,draws=bool(draws),
        valid_draws=bool(draws) and all(c['args'][0]>0 and c['args'][1]==255 and c['args'][2]<=50000 and c['args'][3]<=2048 for c in draws),
        no_validation_failure=not any(s['graphics']['last_hresult'] for s in snapshots))
    report=dict(result='PASS' if all(checks.values()) else 'FAIL',checks=checks,snapshots=len(snapshots),
        draws_audited=len(draws),complete_banks=complete_banks,presented_frames=base['presented_frames'],installed=False,
        scope='Windows native D3D12 with scripted list reset; the original Xbox Close HRESULT remains hardware-unconfirmed')
    path=root/'recording-review.json';path.write_text(json.dumps(report,indent=2));print(report['result'],path,checks)
    return 0 if report['result']=='PASS' else 1
if __name__=='__main__':raise SystemExit(main())
