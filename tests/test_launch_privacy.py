"""The GoldSrc command line can contain +sv_password and +password."""
from pathlib import Path
import re
import unittest


class LaunchPrivacy(unittest.TestCase):
    def test_no_command_line_in_launch_or_error_logs(self):
        src = (Path(__file__).parents[1] / 'src/repack/stub.c').read_text(encoding='utf-8')
        for call in re.findall(r'hl_log\(.*?\);', src, re.S):
            self.assertNotRegex(call, r'\b(cmd|pass|argv|GetCommandLineW)\b')


if __name__ == '__main__':
    unittest.main()
