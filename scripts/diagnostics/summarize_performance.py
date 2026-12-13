"""Summarize an explicitly reviewed gameplay interval; never infer its phase."""
import argparse
import csv
import json
from pathlib import Path
import statistics


def summarize(root, start, end):
    summary = json.loads((root / 'summary.json').read_text())
    if summary.get('debugger_attached'):
        raise ValueError('Debugger runs are excluded from performance comparisons')
    if summary.get('renderer_matches_request') is False:
        raise ValueError('Renderer does not match the requested backend')
    if summary.get('intrusive_diagnostics'):
        raise ValueError('CPU snapshots are excluded from performance comparisons')
    with (root / 'user/samples.csv').open() as stream:
        rows = list(csv.DictReader(stream))
    selected = [r for r in rows if start <= float(r['running_seconds']) <= end]
    if not selected:
        raise ValueError('No samples in selected running-time interval')
    seconds = sum(float(r['interval_seconds']) for r in selected)
    frames = sum(int(r['delta_frames']) for r in selected)
    fps = [float(r['fps']) for r in selected]
    result = dict(run=str(root.resolve()), interval_running_seconds=[start,end],
        phase='USER_REVIEW_REQUIRED', samples=len(selected), sampled_seconds=round(seconds,3),
        frames=frames, mean_fps=round(frames/seconds,3), median_sample_fps=statistics.median(fps),
        min_sample_fps=min(fps), max_sample_fps=max(fps),
        time_at_least_58_fps_percent=round(100*sum(float(r['interval_seconds']) for r in selected if float(r['fps'])>=58)/seconds,2),
        time_at_least_29_fps_percent=round(100*sum(float(r['interval_seconds']) for r in selected if float(r['fps'])>=29)/seconds,2),
        clean_exit=summary.get('process',{}).get('exit_code')==0,
        scope=summary.get('scope'), executable_sha256=summary.get('executable_sha256'))
    timing_file = root / 'user/frame-times.csv'
    start_file = root / 'user/running-start-ms'
    if timing_file.exists() and start_file.exists():
        start_tick = int(start_file.read_text())
        malformed = 0
        intervals = []
        with timing_file.open() as stream:
            for row in csv.DictReader(stream):
                try:
                    tick = int(row['tick_ms'])
                    duration = float(row['interval_us'])
                except (ValueError, TypeError, KeyError):
                    malformed += 1
                    continue
                if start <= (tick-start_tick)/1000 <= end and duration > 0:
                    intervals.append(duration/1000)
        intervals.sort()
        result['malformed_frame_timing_rows'] = malformed
        if intervals:
            percentile = lambda p: intervals[min(len(intervals)-1, int((len(intervals)-1)*p))]
            worst = intervals[-max(1, (len(intervals)+99)//100):]
            result['frame_stability'] = dict(frames=len(intervals), p50_ms=round(percentile(.5),3),
                p95_ms=round(percentile(.95),3), p99_ms=round(percentile(.99),3),
                max_ms=round(max(intervals),3), one_percent_low_fps=round(1000/statistics.mean(worst),3),
                intervals_over_33ms=sum(v>1000/30 for v in intervals),
                intervals_over_50ms=sum(v>50 for v in intervals),
                intervals_within_58fps_budget_percent=round(100*sum(v<=1000/58 for v in intervals)/len(intervals),2),
                intervals_within_60fps_budget_percent=round(100*sum(v<=1000/60 for v in intervals)/len(intervals),2))
            healthy = not malformed and result['clean_exit'] and not summary.get('renderer_errors') and not summary.get('failure')
            result['stable_near_60'] = bool(healthy and result['mean_fps'] >= 58 and percentile(.95) <= 18.5 and
                percentile(.99) <= 25 and result['frame_stability']['one_percent_low_fps'] >= 50)
            result['stable_near_60_criteria'] = 'mean >=58 FPS; p95 <=18.5ms; p99 <=25ms; 1% low >=50 FPS. Requires independent visual gameplay review.'
            result['stable_near_30'] = bool(healthy and result['mean_fps'] >= 29 and percentile(.95) <= 36 and
                percentile(.99) <= 40 and result['frame_stability']['one_percent_low_fps'] >= 25)
            result['stable_near_30_criteria'] = 'mean >=29 FPS; p95 <=36ms; p99 <=40ms; 1% low >=25 FPS. Requires independent visual gameplay review.'

    return result


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--run',type=Path,action='append',required=True)
    p.add_argument('--start',type=float,required=True)
    p.add_argument('--end',type=float,required=True)
    p.add_argument('--output',type=Path)
    a=p.parse_args()
    if a.start<0 or a.end<=a.start: p.error('Require 0 <= start < end')
    result=[summarize(r,a.start,a.end) for r in a.run]
    text=json.dumps(result,indent=2)
    if a.output: a.output.write_text(text)
    print(text)
