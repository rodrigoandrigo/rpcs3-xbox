import csv
import json
from pathlib import Path
import tempfile
import unittest
from summarize_performance import summarize

class PerformanceSummaryTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root/'user').mkdir()
        (self.root/'summary.json').write_text(json.dumps({'process':{'exit_code':0},'debugger_attached':False}))
    def samples(self, rows):
        with (self.root/'user/samples.csv').open('w',newline='') as stream:
            writer=csv.writer(stream)
            writer.writerow(['running_seconds','interval_seconds','delta_frames','fps'])
            writer.writerows(rows)
    def test_weighted_rate_and_window(self):
        self.samples([[0,1,999,999],[65,.5,30,60],[66,1.5,60,40],[200,1,999,999]])
        report=summarize(self.root,65,115)
        self.assertEqual(report['mean_fps'],45)
        self.assertEqual(report['samples'],2)
    def test_tail_spike_rejects_stability(self):
        self.samples([[65,1,60,60],[66,1,60,60]])
        (self.root/'user/running-start-ms').write_text('1000')
        with (self.root/'user/frame-times.csv').open('w',newline='') as stream:
            writer=csv.writer(stream)
            writer.writerow(['tick_ms','frame','interval_us'])
            for i in range(120): writer.writerow([66000+i*16,i+1,16667])
        report=summarize(self.root,65,115)
        self.assertTrue(report['stable_near_60'])
        with (self.root/'user/frame-times.csv').open('a') as stream: stream.write('69000,121,100000\n')
        report=summarize(self.root,65,115)
        self.assertFalse(report['stable_near_60'])
        self.assertEqual(report['frame_stability']['intervals_over_50ms'],1)
    def test_corrupt_timing_cannot_pass_stability(self):
        self.samples([[65,1,30,30],[66,1,30,30]])
        (self.root/'user/running-start-ms').write_text('1000')
        timing=self.root/'user/frame-times.csv'
        timing.write_text('tick_ms,frame,interval_us\n66000,1,33333\n66033,2,33333\n,3,33333\n')
        report=summarize(self.root,65,115)
        self.assertEqual(report['malformed_frame_timing_rows'],1)
        self.assertEqual(report['frame_stability']['frames'],2)
        self.assertFalse(report['stable_near_30'])

    def test_debugger_excluded(self):
        (self.root/'summary.json').write_text(json.dumps({'debugger_attached':True}))
        with self.assertRaises(ValueError): summarize(self.root,65,115)
    def test_wrong_renderer_excluded(self):
        (self.root/'summary.json').write_text(json.dumps({'renderer_matches_request':False}))
        with self.assertRaisesRegex(ValueError,'requested backend'): summarize(self.root,65,115)
    def test_cpu_snapshot_excluded(self):
        (self.root/'summary.json').write_text(json.dumps({'intrusive_diagnostics':True}))
        with self.assertRaisesRegex(ValueError,'CPU snapshots'): summarize(self.root,65,115)
    def test_thirty_fps_tail_threshold(self):
        self.samples([[65,1,30,30],[66,1,30,30]])
        (self.root/'user/running-start-ms').write_text('1000')
        with (self.root/'user/frame-times.csv').open('w',newline='') as stream:
            writer=csv.writer(stream)
            writer.writerow(['tick_ms','frame','interval_us'])
            for i in range(60): writer.writerow([66000+i*33,i+1,33333])
        report=summarize(self.root,65,115)
        self.assertTrue(report['stable_near_30'])
        self.assertFalse(report['stable_near_60'])
        with (self.root/'user/frame-times.csv').open('a') as stream: stream.write('69000,61,80000\n')
        self.assertFalse(summarize(self.root,65,115)['stable_near_30'])

if __name__=='__main__': unittest.main()
