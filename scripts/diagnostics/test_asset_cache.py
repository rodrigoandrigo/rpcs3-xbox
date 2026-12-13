import tempfile
import unittest
from pathlib import Path
from asset_cache import publish, restore


class AssetCacheTest(unittest.TestCase):
    def test_reuse_is_private_and_does_not_include_profiles(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            user, cache = root / 'first', root / 'cache'
            files = {'firmware.ready': '4.92', 'rpcs3/dev_flash/sys/module.sprx': 'firmware',
                     'title.txt': 'NPEB12345\nDemo', 'rpcs3/dev_hdd0/game/NPEB12345/USRDIR/EBOOT.BIN': 'game',
                     'rpcs3/config.yml': 'experimental', 'rpcs3/dev_hdd0/home/save': 'save'}
            for name, content in files.items():
                target = user / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(content)
            for kind, identity in [('firmware', 'a' * 64), ('game', 'b' * 64)]:
                self.assertTrue(publish(cache, kind, identity, user))
                self.assertFalse(publish(cache, kind, identity, user))
                self.assertTrue(restore(cache, kind, identity, root / 'second'))
            second = root / 'second'
            self.assertFalse((second / 'rpcs3/config.yml').exists())
            self.assertFalse((second / 'rpcs3/dev_hdd0/home').exists())
            (second / 'rpcs3/dev_flash/sys/module.sprx').write_text('changed')
            self.assertTrue(restore(cache, 'firmware', 'a' * 64, root / 'third'))
            self.assertEqual((root / 'third/rpcs3/dev_flash/sys/module.sprx').read_text(), 'firmware')
            self.assertFalse(restore(cache, 'game', 'c' * 64, root / 'third'))
            # Same-size corruption must also be rejected, not silently reused.
            (cache / ('game/' + 'b' * 64) / 'user/rpcs3/dev_hdd0/game/NPEB12345/USRDIR/EBOOT.BIN').write_text('oops')
            with self.assertRaisesRegex(RuntimeError, 'invalid'):
                restore(cache, 'game', 'b' * 64, root / 'fourth')

    def test_incomplete_extractions_are_not_published(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for kind in ('firmware', 'game'):
                self.assertFalse(publish(root / 'cache', kind, 'a' * 64, root / 'user'))
            self.assertFalse((root / 'cache').exists())


if __name__ == '__main__':
    unittest.main()
