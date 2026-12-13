"""Windows child processes on a private desktop, bounded by a private job object.

Never switches desktops, polls input, or touches processes it did not create.
"""
import ctypes as C
from ctypes import wintypes as W
import os
from pathlib import Path
import subprocess
import time
import uuid

K = C.WinDLL('kernel32', use_last_error=True)
U = C.WinDLL('user32', use_last_error=True)


class Security(C.Structure):
    _fields_ = [('length', W.DWORD), ('descriptor', W.LPVOID), ('inherit', W.BOOL)]


class Startup(C.Structure):
    _fields_ = [('cb', W.DWORD), ('reserved', W.LPWSTR), ('desktop', W.LPWSTR),
                ('title', W.LPWSTR), ('x', W.DWORD), ('y', W.DWORD),
                ('width', W.DWORD), ('height', W.DWORD), ('xchars', W.DWORD),
                ('ychars', W.DWORD), ('fill', W.DWORD), ('flags', W.DWORD),
                ('show', W.WORD), ('reserved_size', W.WORD), ('reserved2', W.LPVOID),
                ('stdin', W.HANDLE), ('stdout', W.HANDLE), ('stderr', W.HANDLE)]


class ProcessInfo(C.Structure):
    _fields_ = [('process', W.HANDLE), ('thread', W.HANDLE),
                ('pid', W.DWORD), ('tid', W.DWORD)]


class JobLimits(C.Structure):
    _fields_ = [('process_time', C.c_int64), ('job_time', C.c_int64),
                ('flags', W.DWORD), ('minimum_ws', C.c_size_t), ('maximum_ws', C.c_size_t),
                ('active_processes', W.DWORD), ('affinity', C.c_size_t),
                ('priority', W.DWORD), ('scheduling', W.DWORD)]


class IoCounters(C.Structure):
    _fields_ = [(name, C.c_uint64) for name in
                ('read_ops', 'write_ops', 'other_ops', 'read_bytes', 'write_bytes', 'other_bytes')]


class ExtendedLimits(C.Structure):
    _fields_ = [('basic', JobLimits), ('io', IoCounters), ('process_memory', C.c_size_t),
                ('job_memory', C.c_size_t), ('peak_process', C.c_size_t), ('peak_job', C.c_size_t)]


U.CreateDesktopW.argtypes = [W.LPCWSTR, W.LPCWSTR, W.LPVOID, W.DWORD, W.DWORD, W.LPVOID]
U.CreateDesktopW.restype = W.HANDLE
U.CloseDesktop.argtypes = [W.HANDLE]
K.CreateJobObjectW.argtypes = [W.LPVOID, W.LPCWSTR]
K.CreateJobObjectW.restype = W.HANDLE
K.SetInformationJobObject.argtypes = [W.HANDLE, C.c_int, W.LPVOID, W.DWORD]
K.AssignProcessToJobObject.argtypes = [W.HANDLE, W.HANDLE]
K.TerminateJobObject.argtypes = [W.HANDLE, W.UINT]
K.CreateFileW.argtypes = [W.LPCWSTR, W.DWORD, W.DWORD, C.POINTER(Security), W.DWORD, W.DWORD, W.HANDLE]
K.CreateFileW.restype = W.HANDLE
K.CreateProcessW.argtypes = [W.LPCWSTR, W.LPWSTR, W.LPVOID, W.LPVOID, W.BOOL,
                           W.DWORD, W.LPVOID, W.LPCWSTR, C.POINTER(Startup), C.POINTER(ProcessInfo)]
K.ResumeThread.argtypes = [W.HANDLE]
K.ResumeThread.restype = W.DWORD
K.WaitForSingleObject.argtypes = [W.HANDLE, W.DWORD]
K.GetExitCodeProcess.argtypes = [W.HANDLE, C.POINTER(W.DWORD)]
K.TerminateProcess.argtypes = [W.HANDLE, W.UINT]
K.CloseHandle.argtypes = [W.HANDLE]


def checked(value):
    if not value:
        raise C.WinError(C.get_last_error())
    return value


def run(argv, cwd, log, timeout, performance_qos=False, new_console=False, background=False):
    """Run one owned process tree; close-job kills descendants, including on errors."""
    desktop_name = 'RPCS3Test_' + uuid.uuid4().hex
    desktop = checked(U.CreateDesktopW(desktop_name, None, None, 0, 0x01FF, None))
    handles = []
    job = process = thread = None
    started = time.monotonic()
    try:
        job = checked(K.CreateJobObjectW(None, None))
        limits = ExtendedLimits()
        limits.basic.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        checked(K.SetInformationJobObject(job, 9, C.byref(limits), C.sizeof(limits)))
        security = Security(C.sizeof(Security), None, True)
        for path, access, creation in [(str(Path(log).resolve()), 0x40000000, 2), ('NUL', 0x80000000, 3)]:
            handle = K.CreateFileW(path, access, 3, C.byref(security), creation, 0x80, None)
            if handle == C.c_void_p(-1).value:
                raise C.WinError(C.get_last_error())
            handles.append(handle)
        startup = Startup()
        startup.cb = C.sizeof(Startup)
        startup.desktop = desktop_name
        startup.flags = 0x101  # STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW
        startup.show = 0
        startup.stdin, startup.stdout, startup.stderr = handles[1], handles[0], handles[0]
        info = ProcessInfo()
        command = C.create_unicode_buffer(subprocess.list2cmdline([str(x) for x in argv]))
        # Assign while suspended: no child can escape the owned process tree.
        # Builds may request an owned hidden console to select UTF-8 for MSVC
        # /showIncludes. It remains on the private desktop with stdin=NUL.
        creation_flags = 0x00000014 if new_console else 0x08000004
        if background:
            creation_flags |= 0x00004000  # BELOW_NORMAL_PRIORITY_CLASS; owned build only
        checked(K.CreateProcessW(None, command, None, None, True, creation_flags,
                                 None, str(Path(cwd).resolve()), C.byref(startup), C.byref(info)))
        process, thread = info.process, info.thread
        checked(K.AssignProcessToJobObject(job, process))
        qos = None
        if performance_qos:
            class PowerState(C.Structure):
                _fields_ = [('version',W.ULONG),('control',W.ULONG),('state',W.ULONG)]
            # Explicit HighQoS and honor this process's timer-resolution requests.
            # These are process-local power policies, never a priority boost.
            state = PowerState(1,0x1|0x4,0)
            try:
                api = K.SetProcessInformation
                api.argtypes = [W.HANDLE,C.c_int,W.LPVOID,W.DWORD]
                api.restype = W.BOOL
                ok = bool(api(process,4,C.byref(state),C.sizeof(state)))
                qos = dict(applied=ok,control_mask=state.control,state_mask=state.state,
                           error=0 if ok else C.get_last_error())
            except AttributeError:
                qos = dict(applied=False,error='SetProcessInformation unavailable')

        if K.ResumeThread(thread) == 0xFFFFFFFF:
            raise C.WinError(C.get_last_error())
        wait = K.WaitForSingleObject(process, int(timeout * 1000))
        if wait == 0xFFFFFFFF:
            raise C.WinError(C.get_last_error())
        timed_out = wait == 258
        if timed_out:
            checked(K.TerminateJobObject(job, 124))
            K.WaitForSingleObject(process, 5000)
        code = W.DWORD()
        checked(K.GetExitCodeProcess(process, C.byref(code)))
        return dict(exit_code=code.value, timed_out=timed_out, pid=info.pid,
                    seconds=round(time.monotonic() - started, 3), log=str(Path(log).resolve()),
                    private_desktop=desktop_name, job_tree_isolated=True, performance_qos=qos)
    finally:
        # Also covers a failure assigning the suspended process to the job.
        if process:
            K.TerminateProcess(process, 125)
        if job:
            K.CloseHandle(job)
        for handle in [thread, process, *handles]:
            if handle:
                K.CloseHandle(handle)
        U.CloseDesktop(desktop)
