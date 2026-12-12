#pragma once
#include "Emu/RSX/D3D12/D3D12RuntimeStatus.h"
namespace uwp_compile
{
struct compile_screen_state {unsigned total,done,ftotal,fdone;bool active;std::string text,title;};
inline compile_screen_state select(unsigned total,unsigned done,unsigned ftotal,unsigned fdone,bool native,const std::string& text)
{
        compile_screen_state p{total,done,ftotal,fdone,false,{},"Compiling PPU code"};
        p.active=(p.total&&p.done<p.total)||(p.ftotal&&p.fdone<p.ftotal);
        (void)native; // Backend-independent PPU screen; RSX uses the shared native dialogs.
        if(!p.active)p.text=text;
        return p;
}
}
