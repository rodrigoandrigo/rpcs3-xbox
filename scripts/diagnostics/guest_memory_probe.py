"""Read two guest-memory aliases in a test-owned process. Never writes process memory."""
import argparse
import ctypes as C
from ctypes import wintypes as W
import json
from pathlib import Path
import re


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--run',type=Path,required=True)
    p.add_argument('--pid',type=int,required=True)
    p.add_argument('--address',type=lambda s:int(s,0),required=True)
    p.add_argument('--size',type=lambda s:int(s,0),default=128)
    p.add_argument('--find-text',action='append',default=[],help='Read-only ASCII scan of the owned guest range; emit matching addresses only')
    a=p.parse_args();root=a.run.resolve()
    limit=16*1024*1024 if a.find_text else 4096
    if not 0<a.size<=limit or not 0<=a.address<=0x100000000-a.size:p.error('Invalid bounded guest range')
    needles=[value.encode('ascii') for value in a.find_text]
    if any(not value or len(value)>256 for value in needles):p.error('Expected 1..256-byte ASCII search text')
    kernel=C.WinDLL('kernel32',use_last_error=True)
    kernel.OpenProcess.argtypes=[W.DWORD,W.BOOL,W.DWORD];kernel.OpenProcess.restype=W.HANDLE
    kernel.CloseHandle.argtypes=[W.HANDLE]
    kernel.QueryFullProcessImageNameW.argtypes=[W.HANDLE,W.DWORD,W.LPWSTR,C.POINTER(W.DWORD)]
    kernel.K32EnumProcessModules.argtypes=[W.HANDLE,C.POINTER(W.HMODULE),W.DWORD,C.POINTER(W.DWORD)]
    kernel.ReadProcessMemory.argtypes=[W.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
    handle=kernel.OpenProcess(0x410,False,a.pid)
    if not handle:raise C.WinError(C.get_last_error())
    try:
        path=C.create_unicode_buffer(32768);length=W.DWORD(len(path))
        if not kernel.QueryFullProcessImageNameW(handle,0,path,C.byref(length)):raise C.WinError(C.get_last_error())
        if Path(path.value).resolve()!=root/'runtime/rpcs3_uwp_gameplay.exe':raise RuntimeError('Process is not owned by the specified diagnostic run')
        (root/'user/cpu-snapshot.json').write_text(json.dumps(dict(intrusive_diagnostics=True,external_memory_read=True)))
        modules=(W.HMODULE*1024)();needed=W.DWORD()
        if not kernel.K32EnumProcessModules(handle,modules,C.sizeof(modules),C.byref(needed)):raise C.WinError(C.get_last_error())
        base=modules[0]
        linker=(root/'runtime/rpcs3_uwp_gameplay.map').read_text()
        def read(address,size):
            data=C.create_string_buffer(size);copied=C.c_size_t()
            if not kernel.ReadProcessMemory(handle,address,data,size,C.byref(copied)) or copied.value!=size:raise C.WinError(C.get_last_error())
            return data.raw
        result=dict(pid=a.pid,address=hex(a.address),size=a.size,process_memory_modified=False)
        for symbol in ['g_base_addr','g_sudo_addr']:
            match=re.search(r'\?'+symbol+r'@vm@@\S+\s+([0-9a-fA-F]+)\s',linker)
            if not match:raise RuntimeError('Memory symbol unavailable: '+symbol)
            pointer=int.from_bytes(read(base+int(match[1],16)-0x140000000,8),'little')
            if a.find_text:
                matches=[];tail=b'';seen=set()
                for offset in range(0,a.size,4096):
                    try:data=read(pointer+a.address+offset,min(4096,a.size-offset))
                    except OSError:tail=b'';continue
                    combined=tail+data
                    for needle in needles:
                        start=0
                        while (position:=combined.find(needle,start))>=0:
                            address=a.address+offset-len(tail)+position
                            if (needle,address) not in seen:
                                matches.append(dict(text=needle.decode(),address=hex(address),context=repr(combined[max(0,position-24):position+len(needle)+64])))
                                seen.add((needle,address))
                            start=position+len(needle)
                    tail=combined[-255:]
                result[symbol]=matches
                break
            try:result[symbol]=read(pointer+a.address,a.size).hex()
            except OSError as error:result[symbol]=str(error)
        result['aliases_comparable']=not a.find_text and all(re.fullmatch(r'[0-9a-f]{'+str(a.size*2)+r'}',result[key]) is not None for key in ['g_base_addr','g_sudo_addr'])
        result['aliases_equal']=(result['g_base_addr']==result['g_sudo_addr']) if result['aliases_comparable'] else None
        (root/'guest-memory-probe.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
    finally:kernel.CloseHandle(handle)


if __name__=='__main__':main()
