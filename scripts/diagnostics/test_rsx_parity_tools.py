"""Validate parity artifact contracts with fixtures; does not claim GPU execution."""
import io,json,struct,tempfile,unittest
from pathlib import Path
from rsx_parity_clear_adapter import prepare,describe,PITCH,EXTENT,PLANE_BYTES,FIFO_REFERENCE
from rsx_parity_compare import compare
from rsx_parity_surface import export_surface
class ParityTools(unittest.TestCase):
 def fixture(self,root,backend,variant=0):
  case=root/(backend+'-inputs');prepare(case,variant)
  guest=(case/'guest').read_bytes();stream=(case/'stream').read_bytes();raw=bytearray(guest)
  for plane,value in enumerate(struct.unpack('<II',stream)):
   for y in range(EXTENT):raw[plane*PLANE_BYTES+y*PITCH:plane*PLANE_BYTES+y*PITCH+EXTENT*4]=value.to_bytes(4,'big')*EXTENT
  raw+=struct.pack('<II',FIFO_REFERENCE,0)
  folder=root/backend;folder.mkdir();artifacts,violations=describe(folder,bytes(raw),stream,guest)
  self.assertFalse(violations)
  manifest=dict(schema=1,case='pitched-clear',backend=backend,stream_sha256='1'*64,guest_sha256='2'*64,profile_sha256='3'*64,artifacts=artifacts)
  p=folder/'run.json';p.write_text(json.dumps(manifest));return p,case,bytes(raw)
 def test_exact_color_depth_stencil_and_padding(self):
  for variant in [0,1]:
   with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);a,_,_=self.fixture(root,'vulkan',variant);b,_,_=self.fixture(root,'d3d12',variant)
    self.assertTrue(compare(a,b,8,{'color0','depth','stencil','guest_color','guest_zeta','fifo_reference','zpass_no_draw'})['passed'])
    f=b.parent/'color0.bin';x=bytearray(f.read_bytes());x[3]^=1;f.write_bytes(x)
    self.assertFalse(compare(a,b,8,set())['passed'])
 def test_missing_output_not_a_pass(self):
  with tempfile.TemporaryDirectory() as tmp:
   root=Path(tmp);a,_,_=self.fixture(root,'vulkan');b,_,_=self.fixture(root,'d3d12');d=json.loads(b.read_text());del d['artifacts']['depth'];b.write_text(json.dumps(d));self.assertFalse(compare(a,b,8,{'depth'})['passed'])
 def test_guest_padding_corruption_is_reported(self):
  with tempfile.TemporaryDirectory() as tmp:
   root=Path(tmp);_,case,raw=self.fixture(root,'vulkan');raw=bytearray(raw);raw[EXTENT*4]^=1;folder=root/'corrupt';folder.mkdir();_,bad=describe(folder,bytes(raw),(case/'stream').read_bytes(),(case/'guest').read_bytes());self.assertIn('color_padding',bad)
 def test_incomplete_readback_rejects_and_removes_partial_file(self):
  with tempfile.TemporaryDirectory() as tmp:
   root=Path(tmp)
   with self.assertRaises(ValueError):export_surface(io.BytesIO(b'\x00'),root,'color',kind='color',surface_format='argb8',dtype='u8',extent=[1,1],axes=['y','x','channel'],shape=[1,1,4],resolve='single_sample',row_pitch=4)
   self.assertFalse((root/'color.bin').exists())
if __name__=='__main__':unittest.main()
