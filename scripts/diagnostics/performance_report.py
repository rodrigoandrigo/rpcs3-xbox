"""Measure a visually confirmed menu, cinematic or gameplay interval from isolated native-renderer samples.
FPS percentiles describe sampled intervals, not per-frame frametime percentiles.
"""
import argparse,csv,json,math,statistics
from pathlib import Path
from summarize_performance import summarize

def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--run',type=Path,required=True);p.add_argument('--start',type=float,required=True);p.add_argument('--end',type=float,required=True);p.add_argument('--phase',choices=['menu','cinematic','gameplay'],required=True);p.add_argument('--visual-confirmed',action='store_true',help='Use only after checking captures in this interval');a=p.parse_args()
 root=a.run.resolve();summary=json.loads((root/'summary.json').read_text())
 if 'process' not in summary:raise SystemExit('Wait for gameplay.py to finish.')
 with (root/'user/samples.csv').open(newline='') as stream:rows=list(csv.DictReader(stream))
 selected=[r for r in rows if a.start<=float(r['running_seconds'])<a.end and int(r['state'])==3]
 if not selected:raise RuntimeError('No running samples in interval')
 duration=sum(float(r['interval_seconds']) for r in selected);frames=sum(int(r['delta_frames']) for r in selected);fps=sorted(float(r['fps']) for r in selected)
 percentile=lambda q:fps[min(len(fps)-1,math.floor((len(fps)-1)*q))]
 offset=next(float(r['boot_seconds'])-float(r['running_seconds']) for r in rows if float(r['running_seconds'])>=0)
 images=list((root/'user/frames').glob('t_*.png'))
 reference=min(images,key=lambda f:abs(int(f.stem.split('_')[1])-(offset+(a.start+a.end)/2))) if images else None
 if a.visual_confirmed and reference is None:raise RuntimeError('Visual confirmation requires captured frames')
 checks=dict(process=summary['process']['exit_code']==0 and not summary['process']['timed_out'],no_renderer_error=not summary.get('renderer_errors') and not summary.get('failure'),sufficient_samples=len(selected)>=20 and duration>=30)
 measurement_ok=all(checks.values())
 result=dict(result=('PASS' if a.visual_confirmed else 'NEEDS_VISUAL_REVIEW') if measurement_ok else 'FAIL',visual_phase_confirmed=a.visual_confirmed,checks=checks,run=str(root),phase=a.phase,phase_confirmation='Manual review of captured game image required; timing alone does not prove the selected phase',start_running_seconds=a.start,end_running_seconds=a.end,duration_seconds=duration,samples=len(selected),frames=frames,fps_average=frames/duration,fps_sample_p10=percentile(.1),fps_sample_p50=percentile(.5),fps_sample_p90=percentile(.9),fps_sample_min=min(fps),fps_sample_max=max(fps),fraction_samples_ge27=sum(x>=27 for x in fps)/len(fps),fraction_samples_ge54=sum(x>=54 for x in fps)/len(fps),near30_stable=frames/duration>=27 and sum(x>=27 for x in fps)/len(fps)>=.95,near60_stable=frames/duration>=54 and sum(x>=54 for x in fps)/len(fps)>=.95,reference_capture=str(reference) if reference else None,installed=False,scope=('Windows native D3D12 with GPU-to-GPU presentation' if (root/'user/gpu-presentation').exists() else 'Windows offscreen native D3D12')+'; not Xbox hardware; sample percentiles are not per-frame 1 percent lows')
 stability=summarize(root,a.start,a.end)
 result['frame_stability']=stability.get('frame_stability')
 result['malformed_frame_timing_rows']=stability.get('malformed_frame_timing_rows',0)
 result['near30_stable']=a.visual_confirmed and stability.get('stable_near_30',False)
 result['near60_stable']=a.visual_confirmed and stability.get('stable_near_60',False)
 result['near30_criteria']=stability.get('stable_near_30_criteria','Per-frame timing unavailable')
 result['near60_criteria']=stability.get('stable_near_60_criteria','Per-frame timing unavailable')
 output=root/(a.phase+'-performance.json');output.write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2));return 0 if measurement_ok else 1
if __name__=='__main__':raise SystemExit(main())
