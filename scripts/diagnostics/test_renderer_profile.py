import tempfile, unittest
from pathlib import Path
from renderer_profile import summarize

class RendererProfileTest(unittest.TestCase):
    def test_interval_and_inclusive_accounting(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder);user=root/'user';user.mkdir()
            (user/'running-start-ms').write_text('1000')
            (user/'renderer-cpu.csv').write_text('frame,tick_ms,draw_us,draw_calls,texture_bank_us,texture_bank_calls\n1,1500,9000,2,4000,3\n2,2000,3000,1,2000,2\n3,3000,999999,1,1,1\n')
            (user/'renderer-downloads.csv').write_text('tick_ms,format,width,height,depth\n1500,87,16,256,0\n')
            report=summarize(root,.5,2)
            self.assertEqual(report['frames'],2)
            self.assertEqual(report['stages']['draw']['mean_ms'],6)
            self.assertEqual(report['stages']['texture_bank']['mean_ms'],3)
            self.assertEqual(report['downloads'],1)
            self.assertEqual(report['download_groups'][0]['height'],'256')
    def test_old_unstamped_profile_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder);user=root/'user';user.mkdir()
            (user/'running-start-ms').write_text('1')
            (user/'renderer-cpu.csv').write_text('frame,draw_us\n1,10\n')
            with self.assertRaisesRegex(ValueError,'no timestamp'):summarize(root,0,1)

    def test_vertex_counters_use_selected_interval(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder);user=root/'user';user.mkdir()
            (user/'running-start-ms').write_text('1000')
            (user/'renderer-cpu.csv').write_text('frame,tick_ms,vertex_upload_bytes,vertex_prefix_bytes_avoided,vertex_compacted_draws\n1,1500,64,128,2\n2,2000,32,0,0\n3,3000,999,999,999\n')
            report=summarize(root,.5,2)
            self.assertEqual(report['vertex_upload'],dict(vertex_upload_bytes=96,vertex_prefix_bytes_avoided=128,vertex_compacted_draws=2))

if __name__=='__main__':unittest.main()
