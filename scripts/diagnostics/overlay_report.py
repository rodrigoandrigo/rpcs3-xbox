"""Validate shared loading dialogs and live performance overlays on scripted Limbo captures."""
import argparse,csv,hashlib,json
from pathlib import Path
from PIL import Image

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--run',required=True,type=Path)
    a=p.parse_args();root=a.run.resolve();user=root/'user'
    summary=json.loads((root/'summary.json').read_text())
    if 'process' not in summary:raise SystemExit('Run is still in progress; validate after gameplay.py exits.')
    log=(user/'rpcs3/RPCS3.log').read_text(encoding='utf-8-sig',errors='replace')
    progress=[]
    for value in (0,50,100):
        with Image.open(user/f'overlay-loading-{value}.png') as im:
            rgb=im.convert('RGB')
            progress.append(dict(value=value,loading=sum(min(rgb.getpixel((x,443)))>240 for x in range(240,1040)),
                compiling=sum(min(rgb.getpixel((x,493)))>240 for x in range(240,1040))))
    rows=list(csv.DictReader((user/'samples.csv').open()))
    offsets=[float(r['boot_seconds'])-float(r['running_seconds']) for r in rows if float(r['running_seconds'])>0]
    offset=sorted(offsets)[len(offsets)//2]
    frames=[]
    for path in sorted((user/'frames').glob('*.png')):
        t=int(path.stem.split('_')[1])-offset
        with Image.open(path) as im:
            rgb=im.convert('RGB');w,h=rgb.size
            mask=bytes(int(r>100 and g>60 and b<80 and r>b*1.5) for r,g,b in (rgb.get_flattened_data() if hasattr(rgb,"get_flattened_data") else rgb.getdata()))
            right=sum(mask[y*w+x] for y in range(h//2) for x in range(w//2,w))
            left=sum(mask[y*w+x] for y in range(h//2,h) for x in range(w//2))
            frames.append(dict(path=str(path),running_seconds=round(t,2),top_right=right,bottom_left=left,mask_sha256=hashlib.sha256(mask).hexdigest()))
    timeline=user/'menu-timeline.csv'
    if timeline.exists():
        actions=list(csv.DictReader(timeline.open()))
        pauses=[row for row in actions if row['action']=='pause']
        refreshes=[row for row in actions if row['action']=='native_refresh']
        resumes=[row for row in actions if row['action']=='resume']
        before=[f for f in frames if offset+2<int(Path(f['path']).stem.split('_')[1])<float(pauses[0]['begin_ms'])/1000-.5]
        off=[f for f in frames if float(refreshes[0]['end_ms'])/1000+.5<int(Path(f['path']).stem.split('_')[1])<float(pauses[1]['begin_ms'])/1000-.5]
        after=[f for f in frames if int(Path(f['path']).stem.split('_')[1])>float(resumes[1]['end_ms'])/1000+1]
    else:
        before=[f for f in frames if 4<f['running_seconds']<18]
        off=[f for f in frames if 27<f['running_seconds']<42]
        after=[f for f in frames if f['running_seconds']>53]
    expected=[line.split()[1] for line in Path(__file__).with_name('overlay_actions.txt').read_text().splitlines() if line.strip()]
    events=(user/'menu-events.txt').read_text().splitlines()
    schedule=[int(line.split()[0])*1000 for line in Path(__file__).with_name('overlay_actions.txt').read_text().splitlines() if line.strip()]
    schedule_ok=not timeline.exists() or all(float(row['begin_ms'])+100>=offset*1000+at for row,at in zip(actions,schedule))
    checks=dict(timeline_schedule=schedule_ok,loading_bars=all(v['loading']==800 and abs(v['compiling']-v['value']*8)<=1 for v in progress),
        overlay_initial=bool(before) and all(f['top_right']>100 for f in before),
        overlay_disabled=bool(off) and all(f['top_right']==0 and f['bottom_left']==0 for f in off),
        overlay_reenabled_moved=bool(after) and all(f['bottom_left']>100 and f['top_right']==0 for f in after),
        metrics_refresh=len({f['mask_sha256'] for f in before+after})>2,
        actions=events==expected,process=summary['process']['exit_code']==0 and not summary['process']['timed_out'],
        no_renderer_errors=not summary['renderer_errors'] and not summary.get('failure'),
        per_frame_visibility='D3D12_SHARED_UI: visible=0' in log and 'D3D12_SHARED_UI: visible=1' in log)
    report=dict(result='PASS' if all(checks.values()) else 'FAIL',checks=checks,progress=progress,frames=frames,
        installed=False,input_isolated=True,scope='Windows shared RSX dialogs and frontend settings on a private desktop; Xbox hardware unverified')
    output=root/'overlay-review.json';output.write_text(json.dumps(report,indent=2));print(report['result'],checks,output)
    return 0 if report['result']=='PASS' else 1
if __name__=='__main__':raise SystemExit(main())
