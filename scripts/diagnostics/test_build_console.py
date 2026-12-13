import tempfile
import unittest
from pathlib import Path
import sys
from isolated_process import run


class BuildConsoleTest(unittest.TestCase):
    def test_utf8_console_stays_on_private_desktop(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory)
            probe=root/'codepage.py'
            probe.write_text("import ctypes; assert ctypes.WinDLL('kernel32').GetConsoleOutputCP()==65001; print('UTF8_CONSOLE_PASS')")
            isolation=Path(__file__).with_name('probe_isolation.py').resolve()
            script=root/'build.cmd'
            script.write_text('@echo off\nchcp 65001 >nul\nif errorlevel 1 exit /b 1\n"'+sys.executable+'" "'+str(probe)+'"\nif errorlevel 1 exit /b 2\n"'+sys.executable+'" "'+str(isolation)+'"\nexit /b %errorlevel%\n')
            log=root/'build.log'
            result=run(['cmd.exe','/d','/c',script],root,log,30,new_console=True)
            self.assertEqual(result['exit_code'],0,log.read_text(errors='replace'))
            self.assertIn('UTF8_CONSOLE_PASS',log.read_text())
            self.assertIn('INPUT_ISOLATION_PASS',log.read_text())


if __name__=='__main__':
    unittest.main()
