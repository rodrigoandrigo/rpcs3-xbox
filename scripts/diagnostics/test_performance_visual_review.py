import csv, json, subprocess, sys, tempfile, unittest
from pathlib import Path

class VisualReviewTest(unittest.TestCase):
    def test_thirty_fps_loading_is_not_confirmed_gameplay(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder);user=root/'user';user.mkdir()
            (root/'summary.json').write_text(json.dumps(dict(process=dict(exit_code=0,timed_out=False),renderer_errors=[])))
            (user/'running-start-ms').write_text('1000')
            with (user/'samples.csv').open('w',newline='') as stream:
                out=csv.DictWriter(stream,fieldnames=['boot_seconds','running_seconds','interval_seconds','delta_frames','fps','state']);out.writeheader()
                for n in range(31):out.writerow(dict(boot_seconds=n+1,running_seconds=n,interval_seconds=1,delta_frames=30,fps=30,state=3))
            with (user/'frame-times.csv').open('w',newline='') as stream:
                out=csv.DictWriter(stream,fieldnames=['tick_ms','interval_us']);out.writeheader()
                for n in range(900):out.writerow(dict(tick_ms=1000+n*1000//30,interval_us=33333))
            script=Path(__file__).with_name('performance_report.py')
            completed=subprocess.run([sys.executable,str(script),'--run',str(root),'--start','0','--end','30','--phase','gameplay'],capture_output=True,text=True,check=True)
            report=json.loads(completed.stdout)
            self.assertEqual(report['fps_average'],30)
            self.assertEqual(report['result'],'NEEDS_VISUAL_REVIEW')
            self.assertFalse(report['visual_phase_confirmed'])
            self.assertFalse(report['near30_stable'])

if __name__=='__main__':unittest.main()
