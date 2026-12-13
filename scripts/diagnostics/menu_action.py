"""Dispatch shared pause-menu callbacks in an owned standalone script session."""
import argparse,json,time
from pathlib import Path

def dispatch(root,action,timeout=180):
    root=Path(root).resolve();summary=json.loads((root/'summary.json').read_text())
    if summary.get('installed_msix') is not False or not (root/'runtime/rpcs3_uwp_gameplay.exe').is_file():
        raise RuntimeError('Not an isolated standalone diagnostic')
    user=root/'user'
    if (user/'session.done').exists():raise RuntimeError('Session has ended')
    request=user/'menu.request';reply=user/'menu.reply'
    if request.exists():raise RuntimeError('A menu request is already pending')
    reply.unlink(missing_ok=True)
    temporary=user/'menu.request.tmp';temporary.write_text(action,encoding='utf-8');temporary.replace(request)
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        if reply.exists():
            result=reply.read_text(encoding='utf-8')
            if result=='OK\n'+action:return
            raise RuntimeError(result)
        if (user/'session.done').exists():raise RuntimeError('Session ended during action')
        time.sleep(.05)
    raise TimeoutError(action)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--run',required=True,type=Path);p.add_argument('action');a=p.parse_args()
    dispatch(a.run,a.action);print('DISPATCHED:',a.action)
