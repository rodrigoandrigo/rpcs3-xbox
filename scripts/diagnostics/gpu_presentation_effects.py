"""Verify real shared-GPU Limbo gameplay, overlay, pause, screenshot and restart. Never installs or uses physical input."""
import argparse,csv,json,time
from pathlib import Path
import numpy as np
from PIL import Image
from menu_action import dispatch
from menu_effects import Suite

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--run',type=Path,required=True);p.add_argument('--incremental-state',action='store_true');p.add_argument('--gpu-cache',action='store_true');options=p.parse_args()
    root=options.run.resolve();user=root/'user';checks=[]
    # Reused firmware/game profiles can still be copying when the suite starts.
    marker_deadline=time.monotonic()+180
    while not (user/'gpu-presentation').is_file():
        if (user/'session.done').exists():raise RuntimeError('Session ended before GPU startup')
        if time.monotonic()>marker_deadline:raise ValueError('Launch gameplay.py with --gpu-presentation; GPU marker did not arrive')
        time.sleep(.5)
    deadline=time.monotonic()+240
    while time.monotonic()<deadline:
        try:
            row=list(csv.DictReader((user/'samples.csv').open()))[-1]
            if float(row['running_seconds'])>12 and int(row['frames'])>20:break
        except (OSError,IndexError,KeyError):pass
        time.sleep(.5)
    else:raise TimeoutError('No GPU host frames after startup')
    for action in ['pause','assert_paused','assert_save','load','assert_running']:dispatch(root,action)
    def gameplay_frame(timeout=120):
        deadline=time.monotonic()+timeout
        while time.monotonic()<deadline:
            before=time.time();(user/'capture.request').write_text('1');time.sleep(2)
            frame=max((user/'frames').glob('*.png'),key=lambda p:p.stat().st_mtime)
            if frame.stat().st_mtime>=before and Suite.eyes(frame):return frame
        raise AssertionError('No actual gameplay with visible player from GPU host capture')
    evidence=gameplay_frame();s=Suite(root,evidence)
    def record(name,passed,detail):
        checks.append(dict(name=name,passed=bool(passed),detail=detail));save();print('PASS' if passed else 'FAIL',name,detail,flush=True)
        if not passed:raise AssertionError(name)
    def save():
        (root/'gpu-presentation-review.json').write_text(json.dumps(dict(installed=False,physical_input=False,scope='Same shared-GPU host and overlay as UWP, offscreen D3D11 target on private desktop; XAML activation and Xbox hardware not exercised',gameplay_evidence=str(evidence),checks=checks),indent=2))
        lines=['# Limbo: apresentação D3D12 GPU→GPU','',
               'Sessão isolada por scripts, desktop privado e controle virtual. Nenhum pacote/certificado instalado. Usa o mesmo consumidor GPU e overlay do aplicativo, com destino D3D11 offscreen; não ativa XAML nem valida hardware Xbox.','',
               '| Teste | Resultado | Evidência |','| --- | --- | --- |']
        for c in checks:lines.append(f'| {c["name"]} | {"PASS" if c["passed"] else "FAIL"} | {str(c["detail"]).replace("|","/")} |')
        lines+=['',f'[Captura de gameplay]({evidence.as_posix()})','',
                'Readbacks de screenshot e capturas diagnósticas são intencionais e contabilizados separadamente. Os contadores de frame medem consumo/submissão da ponte GPU; o teste offscreen não mede apresentação física da tela.','']
        (root/'gpu-presentation-review.md').write_text('\n'.join(lines),encoding='utf-8')
    try:
        s.configure({'Stats overlay':0,'Debug overlay':0,'Input debug overlay':0,'Frame limit':'60'})
        time.sleep(2);before=s.runtime();quiet=s.phase('gpu_only_gameplay',8);after=s.runtime()
        record('GPU gameplay without frame readback',after['gpu_host_frames']-before['gpu_host_frames']>50 and after['cpu_frame_readbacks']==before['cpu_frame_readbacks'],dict(before=before['gpu_host_frames'],after=after['gpu_host_frames'],cpu_readbacks_before=before['cpu_frame_readbacks'],cpu_readbacks_after=after['cpu_frame_readbacks'],image=quiet['image']['path']))
        if options.incremental_state:
            delta={k:after[k]-before[k] for k in ['sampler_resolves','sampler_state_updates','sampler_state_reuses','fragment_sampler_invalidations','vertex_sampler_invalidations']}
            record('Incremental sampler/program state in actual gameplay',delta['sampler_resolves']>100 and delta['sampler_state_reuses']>0 and delta['sampler_state_updates']<20*delta['sampler_resolves'] and delta['vertex_sampler_invalidations']<delta['sampler_resolves'],delta)
            off,on=s.pair('Anisotropic filter',0,4,4)
            record('Incremental state preserves runtime sampler overrides',16 in s.values(on,'gpu_sampler','anisotropy'),dict(bound_anisotropy=sorted(set(s.values(on,'gpu_sampler','anisotropy')))))
            s.configure({'Anisotropic filter':0})
        if options.gpu_cache:
            keys=['blit_attempts','blit_gpu_copies','blit_gpu_scaled','blit_cache_hits','blit_cpu_fallbacks','surface_readback_bytes','occlusion_queries','occlusion_segments','occlusion_results','occlusion_waits','occlusion_readback_bytes','occlusion_zero_results']
            observation=dict(window={k:after[k]-before[k] for k in keys},total={k:after[k] for k in keys},scope='Guest activity only; zero activity is not certified as exercised. Dedicated GPU component tests cover copy/scaling and visible/depth-occluded queries.')
            (root/'gpu-cache-observation.json').write_text(json.dumps(observation,indent=2))
            print('GPU_CACHE_OBSERVATION',observation,flush=True)
        left,right=s.pair('Stats overlay',0,1,4)
        record('GPU stats overlay pixels',left['image']['colored_pixels']==0 and right['image']['colored_pixels']>100 and s.runtime()['gpu_overlay_draws']>0,dict(off=left['image']['path'],on=right['image']['path'],colored_pixels=right['image']['colored_pixels']))
        s.configure({'Stats overlay':0});s.pause();before=s.runtime();a=s.capture('gpu_pause_before');time.sleep(2);s.action('native_refresh');b=s.capture('gpu_pause_after');after=s.runtime()
        with Image.open(a['path']) as ai,Image.open(b['path']) as bi:frozen=np.array_equal(np.asarray(ai)[450:1000,600:1300],np.asarray(bi)[450:1000,600:1300])
        record('GPU pause and refresh',before['produced']==after['produced'] and frozen,dict(guest_frames=after['produced'],cpu_readbacks_delta=after['cpu_frame_readbacks']-before['cpu_frame_readbacks']))
        previous=set((user/'screenshots').rglob('*.png'));before=s.runtime();s.action('screenshot');s.resume();deadline=time.monotonic()+60;fresh=set()
        while time.monotonic()<deadline:
            fresh=set((user/'screenshots').rglob('*.png'))-previous
            if fresh:break
            time.sleep(.25)
        after=s.runtime();valid=False
        for path in fresh:
            try:
                with Image.open(path) as im:im.load();valid=im.size==(1920,1080)
            except OSError:pass
        record('Screenshot is one explicit readback',valid and after['screenshot_readbacks']==before['screenshot_readbacks']+1 and after['cpu_frame_readbacks']==before['cpu_frame_readbacks'],dict(files=[str(x) for x in fresh],screenshot_delta=after['screenshot_readbacks']-before['screenshot_readbacks'],normal_delta=after['cpu_frame_readbacks']-before['cpu_frame_readbacks']))
        s.configure({'Resolution scale':'200'});frame=gameplay_frame();phase=s.phase('gpu_internal_200',4)
        record('Internal scale and GPU host',any(x['host_width']==2560 and x['host_height']==1440 for x in phase['consumers'].get('internal_resolution',[])) and phase['image']['size']==[1920,1080],dict(image=str(frame),canvas=phase['image']['size']))
        s.configure({'Resolution scale':'100'});s.pause();s.action('restart');s.wait_reboot()
        s.pause();s.action('load');s.wait_reboot();frame=gameplay_frame();time.sleep(2)
        before=s.runtime();phase=s.phase('gpu_after_restart_load',5);after=s.runtime()
        record('Restart/load rebinds GPU queue',after['gpu_host_frames']-before['gpu_host_frames']>20 and before['cpu_frame_readbacks']==after['cpu_frame_readbacks'],dict(image=str(frame),gpu_delta=after['gpu_host_frames']-before['gpu_host_frames'],normal_readback_delta=after['cpu_frame_readbacks']-before['cpu_frame_readbacks']))
        if options.incremental_state:
            delta={k:after[k]-before[k] for k in ['sampler_resolves','sampler_state_updates','sampler_state_reuses','fragment_sampler_invalidations','vertex_sampler_invalidations']}
            record('Incremental state survives restart/load',delta['sampler_resolves']>100 and delta['sampler_state_reuses']>0 and delta['sampler_state_updates']<20*delta['sampler_resolves'],delta)
        s.action('stop');s.action('assert_stopped');(user/'stop.request').write_text('1');save()
    finally:
        (user/'controller.axes').write_text('0 0 0 0');(user/'controller.buttons').write_text('0')
    return 0
if __name__=='__main__':raise SystemExit(main())
