import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import hostmem

MEMINFO = 'MemTotal:       16000000 kB\nMemFree:         1000000 kB\nMemAvailable:    8000000 kB\n'


class HostMemLinuxTests(unittest.TestCase):
    def available(self, files):
        """available_ram() on Linux with these files (path: text); any other path is missing."""
        def read(path):
            if str(path) not in files:
                raise FileNotFoundError(path)
            return files[str(path)]
        with patch.object(hostmem.sys, 'platform', 'linux'), patch.object(hostmem, '_read', side_effect=read):
            return hostmem.available_ram()

    def test_reports_mem_available(self):
        self.assertEqual(self.available({'/proc/meminfo': MEMINFO}), 8000000 * 1024)

    def test_missing_meminfo_gives_none(self):
        self.assertIsNone(self.available({}))

    def test_malformed_mem_available_gives_none(self):
        self.assertIsNone(self.available({'/proc/meminfo': 'MemAvailable:    lots kB\n'}))
        self.assertIsNone(self.available({'/proc/meminfo': 'MemAvailable:\n'}))
        self.assertIsNone(self.available({'/proc/meminfo': 'MemTotal:       16000000 kB\n'}))

    def test_cgroup_limit_caps_mem_available(self):
        files = {'/proc/meminfo': MEMINFO, '/proc/self/cgroup': '0::/box\n',
                 '/sys/fs/cgroup/box/memory.max': '4294967296\n', '/sys/fs/cgroup/box/memory.current': '1073741824\n'}
        self.assertEqual(self.available(files), 3 * 1024 ** 3)

    def test_tightest_limit_of_the_cgroup_and_its_parents_counts(self):
        files = {'/proc/meminfo': MEMINFO, '/proc/self/cgroup': '0::/outer/inner\n',
                 '/sys/fs/cgroup/outer/inner/memory.max': 'max\n',
                 '/sys/fs/cgroup/outer/inner/memory.current': '1073741824\n',
                 '/sys/fs/cgroup/outer/memory.max': '2147483648\n', '/sys/fs/cgroup/outer/memory.current': '1610612736\n'}
        self.assertEqual(self.available(files), 512 * 1024 ** 2)

    def test_no_cgroup_limit_keeps_mem_available(self):
        files = {'/proc/meminfo': MEMINFO, '/proc/self/cgroup': '0::/\n', '/sys/fs/cgroup/memory.max': 'max\n',
                 '/sys/fs/cgroup/memory.current': '877125632\n'}
        self.assertEqual(self.available(files), 8000000 * 1024)

    def test_cgroup_limit_does_not_raise_mem_available(self):
        files = {'/proc/meminfo': MEMINFO, '/sys/fs/cgroup/memory.max': str(64 * 1024 ** 3),
                 '/sys/fs/cgroup/memory.current': '0'}
        self.assertEqual(self.available(files), 8000000 * 1024)


if __name__ == '__main__':
    unittest.main()
