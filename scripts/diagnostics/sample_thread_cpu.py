"""Read host thread CPU times in one isolated emulator; never suspends threads."""
import argparse
import ctypes as C
from ctypes import wintypes as W
import json
from pathlib import Path
import time

k = C.WinDLL('kernel32', use_last_error=True)
class ThreadEntry(C.Structure):
    _fields_ = [('size', W.DWORD), ('usage', W.DWORD), ('id', W.DWORD),
                ('owner', W.DWORD), ('priority', W.LONG), ('delta', W.LONG), ('flags', W.DWORD)]
k.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]; k.OpenProcess.restype = W.HANDLE
k.OpenThread.argtypes = [W.DWORD, W.BOOL, W.DWORD]; k.OpenThread.restype = W.HANDLE
k.CloseHandle.argtypes = [W.HANDLE]
k.QueryFullProcessImageNameW.argtypes = [W.HANDLE, W.DWORD, W.LPWSTR, C.POINTER(W.DWORD)]
k.CreateToolhelp32Snapshot.argtypes = [W.DWORD, W.DWORD]; k.CreateToolhelp32Snapshot.restype = W.HANDLE
k.Thread32First.argtypes = [W.HANDLE, C.POINTER(ThreadEntry)]
k.Thread32Next.argtypes = [W.HANDLE, C.POINTER(ThreadEntry)]
k.GetThreadTimes.argtypes = [W.HANDLE] + [C.POINTER(W.FILETIME)] * 4
k.GetThreadDescription.argtypes = [W.HANDLE, C.POINTER(C.c_void_p)]
k.LocalFree.argtypes = [C.c_void_p]; k.LocalFree.restype = C.c_void_p

def snapshot(pid):
    handle = k.CreateToolhelp32Snapshot(4, 0)
    if handle == C.c_void_p(-1).value:
        raise C.WinError(C.get_last_error())
    result = {}
    try:
        entry = ThreadEntry(); entry.size = C.sizeof(entry)
        available = k.Thread32First(handle, C.byref(entry))
        while available:
            if entry.owner == pid:
                thread = k.OpenThread(0x0800, False, entry.id)
                if thread:
                    try:
                        created, exited, kernel, user = (W.FILETIME() for _ in range(4))
                        if k.GetThreadTimes(thread, C.byref(created), C.byref(exited), C.byref(kernel), C.byref(user)):
                            name_ptr = C.c_void_p(); name = ''
                            if k.GetThreadDescription(thread, C.byref(name_ptr)) >= 0 and name_ptr.value:
                                try: name = C.wstring_at(name_ptr)
                                finally: k.LocalFree(name_ptr)
                            value = lambda v: (v.dwHighDateTime << 32) | v.dwLowDateTime
                            result[(entry.id, value(created))] = (value(kernel) + value(user), name)
                    finally: k.CloseHandle(thread)
            available = k.Thread32Next(handle, C.byref(entry))
    finally: k.CloseHandle(handle)
    return result

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', required=True, type=Path)
    parser.add_argument('--pid', required=True, type=int)
    parser.add_argument('--seconds', type=int, default=30)
    args = parser.parse_args(); root = args.run.resolve()
    if not 1 <= args.seconds <= 60: parser.error('seconds must be 1..60')
    report = json.loads((root/'summary.json').read_text())
    if report.get('installed_msix') is not False: raise RuntimeError('Not an isolated test')
    process = k.OpenProcess(0x1000, False, args.pid)
    if not process: raise C.WinError(C.get_last_error())
    try:
        name = C.create_unicode_buffer(32768); length = W.DWORD(len(name))
        if not k.QueryFullProcessImageNameW(process, 0, name, C.byref(length)): raise C.WinError(C.get_last_error())
        if Path(name.value).resolve() != root/'runtime/rpcs3_uwp_gameplay.exe':
            raise RuntimeError('PID is not owned by the requested test')
        before = snapshot(args.pid); start = time.monotonic()
        time.sleep(args.seconds)
        after = snapshot(args.pid); elapsed = time.monotonic() - start
        threads = []
        for key, (total, description) in after.items():
            if key not in before: continue
            cpu = (total-before[key][0])/10000000
            threads.append(dict(tid=key[0], name=description, cpu_seconds=cpu,
                                one_core_percent=cpu/elapsed*100))
        threads.sort(key=lambda v:v['cpu_seconds'], reverse=True)
        result = dict(pid=args.pid, elapsed_seconds=elapsed, threads=threads,
                      scope='Host CPU accounting only; no thread suspension, input or guest memory access')
        (root/'thread-cpu.json').write_text(json.dumps(result,indent=2))
        print(json.dumps(result,indent=2))
    finally: k.CloseHandle(process)

if __name__ == '__main__': main()
