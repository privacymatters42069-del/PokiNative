"""Memory the machine can still give to new processes, for sizing worker pools (stdlib only, Windows and Linux)."""
import ctypes
import ctypes.wintypes as wt
import sys
from pathlib import PurePosixPath

JOB_OBJECT_EXTENDED_LIMIT_INFORMATION = 9
LIMIT_PROCESS_MEMORY = 0x100
LIMIT_JOB_MEMORY = 0x200
CGROUP = PurePosixPath('/sys/fs/cgroup')   # the cgroup v2 hierarchy (a Linux path on any host)


class _MemStatus(ctypes.Structure):
    _fields_ = [('dwLength', wt.DWORD), ('dwMemoryLoad', wt.DWORD)] + \
               [(n, ctypes.c_ulonglong) for n in ('total', 'avail', 'tpf', 'apf', 'tv', 'av', 'aev')]


class _JobLimits(ctypes.Structure):
    _fields_ = [('PerProcessUserTimeLimit', ctypes.c_longlong), ('PerJobUserTimeLimit', ctypes.c_longlong),
                ('LimitFlags', wt.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wt.DWORD),
                ('Affinity', ctypes.c_size_t), ('PriorityClass', wt.DWORD), ('SchedulingClass', wt.DWORD),
                ('r_ops', ctypes.c_ulonglong), ('w_ops', ctypes.c_ulonglong), ('o_ops', ctypes.c_ulonglong),
                ('r_bytes', ctypes.c_ulonglong), ('w_bytes', ctypes.c_ulonglong), ('o_bytes', ctypes.c_ulonglong),
                ('ProcessMemoryLimit', ctypes.c_size_t), ('JobMemoryLimit', ctypes.c_size_t),
                ('PeakProcessMemoryUsed', ctypes.c_size_t), ('PeakJobMemoryUsed', ctypes.c_size_t)]


def _job_headroom():
    """Bytes left under the memory limit of the job object this process runs in, or None without such a limit."""
    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.QueryInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
    info = _JobLimits()
    # A null handle asks about the job of the calling process.
    if not k32.QueryInformationJobObject(None, JOB_OBJECT_EXTENDED_LIMIT_INFORMATION, ctypes.byref(info),
                                         ctypes.sizeof(info), None):
        return None
    if info.LimitFlags & LIMIT_JOB_MEMORY:
        return max(0, info.JobMemoryLimit - info.PeakJobMemoryUsed)
    if info.LimitFlags & LIMIT_PROCESS_MEMORY:
        return info.ProcessMemoryLimit
    return None


def _read(path):
    with open(path) as f:
        return f.read()


def _cgroup_headroom():
    """Bytes left under the tightest cgroup v2 memory limit (memory.max less memory.current) of this process's cgroup
    and the cgroups above it, or None without such a limit."""
    try:
        own = next((line[3:].strip() for line in _read('/proc/self/cgroup').splitlines() if line.startswith('0::')),
                   '/')
    except OSError:
        own = '/'
    group, headroom = CGROUP / own.lstrip('/'), None
    while True:
        try:
            limit = _read(group / 'memory.max').strip()
            if limit != 'max':
                room = max(0, int(limit) - int(_read(group / 'memory.current')))
                headroom = room if headroom is None else min(headroom, room)
        except (OSError, ValueError):
            pass
        if group == CGROUP or CGROUP not in group.parents:
            return headroom
        group = group.parent


def _linux_available():
    """MemAvailable of /proc/meminfo, capped by the cgroup memory limit if there is one."""
    try:
        line = next(line for line in _read('/proc/meminfo').splitlines() if line.startswith('MemAvailable:'))
        avail = int(line.split()[1]) * 1024
    except (OSError, StopIteration, ValueError, IndexError):
        return None
    headroom = _cgroup_headroom()
    return avail if headroom is None else min(avail, headroom)


def available_ram():
    """Bytes of physical memory new processes can still get, or None where unknown (not Windows or Linux).

    Windows: free physical memory, capped by the memory limit of the job object the process runs in. Linux:
    MemAvailable, capped by the cgroup v2 memory limit of the process's cgroup and its parents."""
    if sys.platform.startswith('linux'):
        return _linux_available()
    if sys.platform != 'win32':
        return None
    status = _MemStatus()
    status.dwLength = ctypes.sizeof(status)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
        return None
    headroom = _job_headroom()
    return status.avail if headroom is None else min(status.avail, headroom)
