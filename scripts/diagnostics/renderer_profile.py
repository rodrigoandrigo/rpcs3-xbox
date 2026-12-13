"""Summarize optional native D3D12 CPU timings over a running-game interval.
Stages are inclusive/nested; their totals must not be added together.
"""
import argparse, collections, csv, json, statistics
from pathlib import Path


def summarize(root, start, end):
    root = Path(root)
    origin = int((root / 'user/running-start-ms').read_text())
    def select(name):
        path = root / 'user' / name
        if not path.exists():
            return []
        with path.open(newline="", encoding="utf-8") as stream:
            rows = list(csv.DictReader(stream))
        if rows and 'tick_ms' not in rows[0]:
            raise ValueError('Profile has no timestamp; cannot select a gameplay interval')
        return [r for r in rows if start <= (int(r['tick_ms']) - origin) / 1000 < end]
    rows = select('renderer-cpu.csv')
    if not rows:
        raise ValueError('No renderer frames in selected interval')
    stages = {}
    for key in rows[0]:
        if key.endswith('_us'):
            stage = key[:-3]
            times = [float(r[key]) / 1000 for r in rows]
            stages[stage] = dict(mean_ms=statistics.mean(times), median_ms=statistics.median(times), max_ms=max(times),
                calls_per_frame=statistics.mean(int(r[stage + '_calls']) for r in rows))
    downloads = select('renderer-downloads.csv')
    groups = collections.Counter((r['format'], r['width'], r['height'], r['depth']) for r in downloads)
    vertex = {key: sum(int(r[key]) for r in rows) for key in
        ('vertex_upload_bytes', 'vertex_prefix_bytes_avoided', 'vertex_compacted_draws') if key in rows[0]}
    return dict(frames=len(rows), start=start, end=end, stages=stages,
        vertex_upload=vertex,
        stage_accounting='Inclusive and nested; do not sum stage times',
        downloads=len(downloads), download_groups=[dict(format=k[0], width=k[1], height=k[2], depth=k[3], count=v)
            for k,v in groups.most_common()], non2d_alias_requests=len(select('renderer-aliases.csv')),
        scope='Scripted Windows native D3D12; not Xbox hardware validation')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run',type=Path,required=True)
    parser.add_argument('--start',type=float,required=True)
    parser.add_argument('--end',type=float,required=True)
    args=parser.parse_args()
    result=summarize(args.run,args.start,args.end)
    text=json.dumps(result,indent=2)
    (args.run/'renderer-profile.json').write_text(text)
    print(text)

if __name__=='__main__':
    main()
