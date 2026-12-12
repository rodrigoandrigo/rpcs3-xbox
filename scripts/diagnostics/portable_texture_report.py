"""Audit portable formats and recording-local transitions after isolated gameplay."""
import argparse,json
from pathlib import Path

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--run',type=Path,required=True);a=p.parse_args()
    root=a.run.resolve();log=(root/'user/rpcs3/RPCS3.log').read_text(encoding='utf-8-sig',errors='replace')
    snapshots=[json.loads(line.split('D3D12 diagnostic: ',1)[1]) for line in log.splitlines() if 'D3D12 diagnostic: ' in line]
    traces=[s['graphics']['resource_trace'] for s in snapshots if s['graphics'].get('resource_trace')]
    # The session-start snapshot predates device creation and any Close, so has no trace yet.
    events=[e for t in traces for e in t.get('history',[])]
    commands=[c for s in snapshots for c in s['graphics'].get('command_trace',{}).get('commands',[])]
    # TextureDescriptor args: slot, dimension, format, resource address.
    descriptors=[c for c in commands if c['api']=='TextureDescriptor']
    formats=sorted({e['format'] for e in events}|{c['args'][2] for c in descriptors})
    close=json.loads((root/'close-review.json').read_text())
    checks=dict(close=close['result']=='PASS',snapshots=len(snapshots)>3,
        tracking_supported=bool(traces) and all(t.get('supported') for t in traces),
        bounded_history=all(len(t.get('history',[]))<=128 for t in traces),
        portable_rg8=49 in formats,no_packed_dxgi=not ({68,69}&set(formats)),
        no_preflight_rejections=all(t.get('rejected',0)==0 and not t.get('validation_error') for t in traces),
        transitions=bool(events),no_hresult=all(s['graphics'].get('last_hresult',0)==0 for s in snapshots))
    report=dict(result='PASS' if all(checks.values()) else 'FAIL',checks=checks,
        formats=formats,snapshots=len(snapshots),transitions_audited=len(events),
        corrected=sum(t.get('corrected',0) for t in traces),redundant=sum(t.get('redundant',0) for t in traces),
        presented_frames=close['presented_frames'],installed=False,
        scope='Windows native D3D12 gameplay; snapshots overlap, counts are observations, not unique GPU events; Xbox requires hardware confirmation')
    path=root/'portable-texture-review.json';path.write_text(json.dumps(report,indent=2));print(report['result'],path,checks)
    return 0 if report['result']=='PASS' else 1
if __name__=='__main__':raise SystemExit(main())
