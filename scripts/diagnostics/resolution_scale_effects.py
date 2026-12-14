"""Measure real D3D12 framebuffer allocations and GPU pixels in isolated Limbo gameplay."""
import argparse,csv,json,time,hashlib
from pathlib import Path
import numpy as np
from PIL import Image
from menu_effects import Suite

def run(s,resume=False):
    previous=s.root/'resolution-scale-review.json'
    results=json.loads(previous.read_text())['results'] if resume and previous.exists() else []
    def observed(name,percent,threshold):
        return next((r for r in results if r['name']==name and r['percent']==percent and r['threshold']==threshold),None) or dump(name,percent,threshold)
    def player_at_reference(path,reference):
        # At 50% a subpixel eye is blurred below the fixed 165/255 threshold.
        # Search only the independently detected player's head, require two
        # distinct bright eyes and a dark body below them, not just any bright pixel.
        x,y=map(int,reference[1:]);gray=np.asarray(Image.open(path).convert('L'))
        x0,y0=x-35,y-18;head=gray[y0:y+19,x0:x+36]
        threshold=max(100.,min(165.,(float(head.max())+float(head.mean()))*.5))
        points=set(zip(*np.nonzero(head>threshold)));parts=[]
        while points:
            seed=points.pop();stack=[seed];part=[seed]
            while stack:
                a,b=stack.pop()
                for dy in [-1,0,1]:
                    for dx in [-1,0,1]:
                        q=(a+dy,b+dx)
                        if q in points:points.remove(q);stack.append(q);part.append(q)
            if 2<=len(part)<=80:parts.append(np.mean(part,axis=0))
        for a in parts:
            for b in parts:
                if 5<abs(a[1]-b[1])<30 and abs(a[0]-b[0])<10:
                    yy,xx=np.mean([a,b],axis=0);xx+=x0;yy+=y0
                    body=gray[int(yy)+10:int(yy)+90,int(xx)-10:int(xx)+10]
                    score=float(np.mean(body<65))
                    if score>.4:return (score,float(xx),float(yy))
        return None
    def player_phase(name):
        for i in range(8):
            phase=s.phase(name+'_'+str(i),2)
            eye=s.eyes(phase['image']['path']) or player_at_reference(phase['image']['path'],results[0]['player_eye'])
            if eye and eye[0]>.3 and phase['frames']>10:return phase
        raise AssertionError('No active gameplay with the player visible after state operation')
    def dump(name,percent,threshold):
        changed_at=int(time.time()*1000)
        s.configure({'Resolution scale':str(percent),'Resolution scale threshold':str(threshold),'Stats overlay':0,'Debug overlay':0,'Input debug overlay':0,'Output scaling':'Bilinear','Frame limit':'60'})
        # Resource retirement/import can take longer than a sampling window.
        # A fresh PNG of the host's previous texture is not a new game frame.
        deadline=time.monotonic()+120;ready=False
        while time.monotonic()<deadline:
            states=s.read_events(changed_at).get('internal_resolution',[])
            matches=[x for x in states if x['guest_width']==1280 and x['guest_height']==720 and x['host_width']==1280*percent//100 and x['host_height']==720*percent//100]
            if len(matches)>=3:ready=True;break
            time.sleep(.25)
        if not ready:raise AssertionError('Scaled gameplay never produced new presented frames')
        phase=s.phase(name,5)
        if phase['frames']<10:raise AssertionError('No active gameplay frames during observation')
        events=phase['consumers'].get('internal_resolution',[])
        if not events:raise AssertionError('No real presented framebuffer observations')
        before=set(s.user.glob('targets-*'));(s.user/'dump_targets').write_text('1')
        deadline=time.monotonic()+60;folder=None
        while time.monotonic()<deadline:
            fresh=set(s.user.glob('targets-*'))-before
            if fresh:
                candidate=next(iter(fresh));manifest=candidate/'surfaces.csv'
                try:
                    rows=list(csv.DictReader(manifest.open()))
                    if rows and all((candidate/r['file']).is_file() for r in rows):folder=candidate;break
                except (OSError,KeyError):pass
            time.sleep(.25)
        if folder is None:raise TimeoutError('No GPU framebuffer dump')
        # Let the producer finish the final manifest row/close before reading.
        time.sleep(.5);rows=list(csv.DictReader((folder/'surfaces.csv').open()));observed=[];captures=[]
        for r in rows:
            gw,gh,w,h,samples=[int(r[k]) for k in ['guest_width','guest_height','width','height','samples']]
            sx=2 if samples>1 else 1;sy=samples//2 if samples>1 else 1
            expected=(max(1,gw*percent//100),max(1,gh*percent//100)) if max(gw,gh)>threshold else (gw,gh)
            if (w,h)!=(expected[0]*sx,expected[1]*sy):raise AssertionError(f'Wrong allocation: {r}; expected {expected}')
            raw=(folder/r['file']).read_bytes()
            if len(raw)!=int(r['row_bytes'])*h:raise AssertionError('Truncated GPU pixels')
            observed.append(dict(address=int(r['address']),depth=int(r['depth']),guest=[gw,gh],host=[w,h],samples=samples))
            if int(r['plane_format']) in [28,87] and w>=320 and h>=180:
                pixels=np.frombuffer(raw,dtype=np.uint8).reshape(h,int(r['row_bytes']))[:,:w*4].reshape(h,w,4)
                rgb=pixels[:,:,:3] if int(r['plane_format'])==28 else pixels[:,:,[2,1,0]]
                if float(rgb.std())>12 and len(captures)<4:
                    target=s.out/f'{name}_internal_{r["id"]}_{w}x{h}.png';Image.fromarray(rgb).save(target)
                    captures.append(dict(path=str(target),sha256=hashlib.sha256(target.read_bytes()).hexdigest(),std=float(rgb.std())))
        if not captures:raise AssertionError('No nonblank internal GPU image')
        if phase['image']['size']!=[1920,1080]:raise AssertionError('Output canvas changed instead of internal resolution')
        if not any(r['guest']==[1280,720] and r['host']==[1280*percent//100,720*percent//100] for r in observed):raise AssertionError('Limbo full-resolution surfaces did not scale')
        eye=s.eyes(phase['image']['path'])
        if not eye and results:eye=player_at_reference(phase['image']['path'],results[0]['player_eye'])
        if not eye or eye[0]<.3:raise AssertionError('Player not found in actual rendered gameplay')
        result=dict(name=name,percent=percent,threshold=threshold,phase=phase,player_eye=eye,surfaces=observed,gpu_images=captures)
        results.append(result);write();print('PASS_INTERNAL_GPU_PIXELS',name,len(observed),'surfaces',eye,flush=True)
        return result
    def write():
        (s.root/'resolution-scale-review.json').write_text(json.dumps(dict(installed=False,physical_input=False,run=str(s.root),results=results),indent=2))
        lines=['# Limbo: escala interna D3D12','',
               'Medições na gameplay do núcleo nativo em Windows, com desktop privado e controle virtual. Sem instalação de pacote ou certificado.',
               'As dimensões vêm dos recursos reais da GPU e dos readbacks brutos; a saída permaneceu em 1920x1080. Não é um benchmark de desempenho.','',
               '| Etapa | Escala | Limiar | Superfícies GPU verificadas | Gameplay |','| --- | --- | --- | --- | --- |']
        for row in results:
            image=Path(row['phase']['image']['path'])
            lines.append(f'| {row["name"]} | {row["percent"]}% | {row["threshold"]} | {len(row["surfaces"])} | [captura]({image.as_posix()}) |')
        lines+=['','## Pixels internos baixados da GPU','']
        for row in results:
            for frame in row['gpu_images']:
                path=Path(frame['path']);lines.append(f'- [{path.name}]({path.as_posix()})')
        lines+=['','A validade da assinatura e o conteúdo do MSIX são auditados separadamente. A ativação UWP e o hardware Xbox não são exercitados por este teste.','']
        (s.root/'resolution-scale-review.md').write_text('\n'.join(lines),encoding='utf-8')
    try:
        for i,percent in enumerate([100,200,50,150,100]):observed('scale_'+str(percent)+'_'+str(i),percent,16)
        small=observed('threshold_1',200,1);large=observed('threshold_512',200,512)
        by_guest=lambda r:{tuple(x['guest']):tuple(x['host']) for x in r['surfaces']}
        sa,sb=by_guest(small),by_guest(large)
        changed=[k for k in sa.keys()&sb.keys() if max(k)<=512 and sa[k]!=sb[k]]
        eligible=[k for k in sa.keys()&sb.keys() if 1<max(k)<=512]
        if eligible and not changed:raise AssertionError('Threshold had no observed effect on eligible small GPU surfaces')
        print('PASS_THRESHOLD_REAL_SURFACES' if changed else 'NO_ELIGIBLE_LIMBO_SURFACE_FOR_THRESHOLD',changed,flush=True)
        # A real save/load at the scaled setting also exercises guest-size readback.
        s.configure({'Resolution scale':'200','Resolution scale threshold':'16'});s.pause();s.action('save');s.action('assert_save');s.wait_reboot()
        saved=player_phase('scaled_save_reload')
        (s.user/'controller.axes').write_text('-32767 0 0 0');time.sleep(1.5);(s.user/'controller.axes').write_text('0 0 0 0')
        moved=s.phase('scaled_moved',3)
        s.pause();s.action('load');s.wait_reboot();loaded=player_phase('scaled_load')
        restored_shift=s.background_shift(saved['image']['path'],loaded['image']['path'])
        moved_shift=s.background_shift(saved['image']['path'],moved['image']['path'])
        if max(map(abs,moved_shift))<12 or max(map(abs,restored_shift))>8:raise AssertionError(f'Scaled position roundtrip failed: moved={moved_shift}, loaded={restored_shift}')
        print('PASS_SCALED_SAVE_MOVE_LOAD',moved_shift,restored_shift,flush=True)
        dump('after_state_load',200,16)
        s.configure({'Resolution scale':'100'});write()
        s.record('Resolution scale','PASS_OBSERVED_EFFECT','Real GPU allocations/pixels at 50/100/150/200%; fixed output, visible player and scaled save/load passed')
        s.record('Resolution scale threshold','PASS_OBSERVED_EFFECT' if changed else 'EXERCISED_NO_ELIGIBLE_SURFACE',f'Thresholds 1 vs 512: changed={changed}; observed guest sizes={list(sa)}. Limbo has no small eligible surface in this window.' if not changed else f'Changed small surfaces: {changed}')
        (s.root/'resolution-scale-pass.txt').write_text('PASS real allocations, GPU pixels, fixed output, player visible, scaled state save/move/load. Threshold exclusion not triggered if Limbo has no eligible small attachment.\n')
    finally:
        (s.user/'controller.buttons').write_text('0');(s.user/'controller.axes').write_text('0 0 0 0');s.save()
    return 0
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--run',type=Path,required=True);p.add_argument('--gameplay-evidence',type=Path,required=True)
    p.add_argument('--resume',action='store_true',help='Reuse completed assertions from this same live run')
    a=p.parse_args();return run(Suite(a.run,a.gameplay_evidence),a.resume)
if __name__=='__main__':raise SystemExit(main())
