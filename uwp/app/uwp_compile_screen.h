#pragma once
#include "Emu/RSX/D3D12/D3D12RuntimeStatus.h"
namespace uwp_compile
{
struct compile_screen_state {unsigned total,done,ftotal,fdone;bool active;std::string text,title;};
inline compile_screen_state select(unsigned total,unsigned done,unsigned ftotal,unsigned fdone,bool native,const std::string& text)
{
        compile_screen_state p{total,done,ftotal,fdone,false,{},"Compiling PPU code"};
        p.active=(p.total&&p.done<p.total)||(p.ftotal&&p.fdone<p.ftotal);
        if(!p.active&&native)
        {
            auto& f=d3d12::runtime::operations[0];auto& g=d3d12::runtime::operations[1];
            if(f.active||g.active)
            {
                p.active=true;p.ftotal=p.fdone=0;
                p.total=static_cast<u32>(f.started.load()+g.started.load());
                p.done=static_cast<u32>(f.completed.load()+g.completed.load());
                p.title=f.active?"Compiling shaders":"Compiling pipelines";
            }
            else if(d3d12::runtime::initialized&&!d3d12::runtime::received)
            {
                p.active=true;p.total=p.done=p.ftotal=p.fdone=0;p.title="Preparing game image";
            }
        }
        if(!p.active)p.text=text;
        return p;
}
}
