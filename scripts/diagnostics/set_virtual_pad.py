"""Send state only to the diagnostic build's virtual controller file."""
import argparse
import datetime
import json
from pathlib import Path
import time

p = argparse.ArgumentParser()
p.add_argument('--run', required=True, type=Path)
p.add_argument('--buttons', required=True)
p.add_argument('--hold-ms', type=int, default=1500)
for axis in ['left-x','left-y','right-x','right-y']:
    p.add_argument('--'+axis,type=float,default=0.0)
a = p.parse_args()
root = a.run.resolve()
report = json.loads((root / 'summary.json').read_text())
if report.get('installed_msix') is not False or not (root / 'runtime/rpcs3_uwp_gameplay.exe').is_file():
    raise RuntimeError('Not an isolated gameplay diagnostic directory')
buttons = {'none':0, 'start':0x10, 'select':0x20, 'cross':0x1000, 'circle':0x2000,
           'square':0x4000, 'triangle':0x8000, 'up':1, 'down':2, 'left':4, 'right':8,
           'move_up':0x0040, 'move_down':0x0080, 'move_left':0x0400, 'move_right':0x0800}
value = 0
for part in a.buttons.split('+'):
    value |= buttons[part]
if not 0 <= a.hold_ms <= 60000:
    raise ValueError('hold-ms must be between 0 and 60000')
path = root / 'user/controller.buttons'
axes=[getattr(a,name) for name in ['left_x','left_y','right_x','right_y']]
if any(not -1.0<=axis<=1.0 for axis in axes):
    raise ValueError('Analog axes must be between -1 and 1')
axes_path=root/'user/controller.axes'
event = dict(utc=datetime.datetime.now(datetime.timezone.utc).isoformat(), buttons=a.buttons, value=value, axes=axes, hold_ms=a.hold_ms)
with (root / 'virtual-input.jsonl').open('a') as log:
    log.write(json.dumps(event) + '\n')
try:
    path.write_text(hex(value))
    axes_path.write_text(' '.join(str(round(axis*32767)) for axis in axes))
    time.sleep(a.hold_ms / 1000)
finally:
    path.write_text('0')
    axes_path.write_text('0 0 0 0')
print('VIRTUAL_PAD_RELEASED:', json.dumps(event))
