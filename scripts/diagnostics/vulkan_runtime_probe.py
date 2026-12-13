"""Probe an app-local Vulkan ICD without installing it or creating a window."""
import argparse
import ctypes as c
import json
import os
from pathlib import Path


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--driver',type=Path,required=True)
    a=p.parse_args();path=a.driver.resolve()
    with os.add_dll_directory(str(path.parent)):
        driver=c.WinDLL(str(path))
        gipa=driver.vk_icdGetInstanceProcAddr;gipa.argtypes=[c.c_void_p,c.c_char_p];gipa.restype=c.c_void_p
        class App(c.Structure):
            _fields_=[('type',c.c_uint32),('next',c.c_void_p),('name',c.c_char_p),('version',c.c_uint32),('engine',c.c_char_p),('engine_version',c.c_uint32),('api',c.c_uint32)]
        class Info(c.Structure):
            _fields_=[('type',c.c_uint32),('next',c.c_void_p),('flags',c.c_uint32),('app',c.POINTER(App)),('layers',c.c_uint32),('layer_names',c.c_void_p),('extensions',c.c_uint32),('extension_names',c.c_void_p)]
        app=App(name=b'RPCS3 diagnostic',api=(1<<22)|(1<<12));info=Info(type=1,app=c.pointer(app));instance=c.c_void_p()
        create=c.WINFUNCTYPE(c.c_int32,c.POINTER(Info),c.c_void_p,c.POINTER(c.c_void_p))(gipa(None,b'vkCreateInstance'))
        status=create(c.byref(info),None,c.byref(instance))
        result=dict(driver=str(path),create_status=status,installed=False,scope='Standalone ICD enumeration; no window or game')
        if status==0:
            enumerate_devices=c.WINFUNCTYPE(c.c_int32,c.c_void_p,c.POINTER(c.c_uint32),c.c_void_p)(gipa(instance,b'vkEnumeratePhysicalDevices'))
            count=c.c_uint32();result['enumerate_status']=enumerate_devices(instance,c.byref(count),None);result['devices']=count.value
            destroy=c.WINFUNCTYPE(None,c.c_void_p,c.c_void_p)(gipa(instance,b'vkDestroyInstance'));destroy(instance,None)
        print(json.dumps(result,indent=2))
        return 0 if status==0 and result.get('devices',0)>0 else 1


if __name__=='__main__':raise SystemExit(main())
