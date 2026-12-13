#pragma once
#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <mutex>

namespace utils::uwp_memory
{
// FromApp allocation must start writable, then gain execute permission. Never
// recommit live JIT pages as RW: Windows changes their protection immediately,
// and an executing thread can fault before the following VirtualProtect call.
inline void* allocate_executable(void* address, SIZE_T size, DWORD type, DWORD protection)
{
    static std::mutex commit_mutex;
    std::lock_guard lock(commit_mutex);
    if(address && (type & MEM_COMMIT) && !(type & MEM_RESERVE))
    {
        const auto start=reinterpret_cast<std::uintptr_t>(address)&~std::uintptr_t(4095);
        const auto unaligned_end=reinterpret_cast<std::uintptr_t>(address)+size;
        if(!size || unaligned_end<reinterpret_cast<std::uintptr_t>(address) || unaligned_end>UINTPTR_MAX-4095)
        { SetLastError(ERROR_INVALID_PARAMETER);return nullptr; }
        const auto end=(unaligned_end+4095)&~std::uintptr_t(4095);
        for(auto cursor=start;cursor<end;)
        {
            MEMORY_BASIC_INFORMATION page{};
            if(!VirtualQuery(reinterpret_cast<void*>(cursor),&page,sizeof(page)))return nullptr;
            const auto next=(std::min)(end,reinterpret_cast<std::uintptr_t>(page.BaseAddress)+page.RegionSize);
            auto* part=reinterpret_cast<void*>(cursor);
            if(page.State==MEM_RESERVE)
            {
                if(!VirtualAllocFromApp(part,next-cursor,MEM_COMMIT,PAGE_READWRITE))return nullptr;
            }
            else if(page.State!=MEM_COMMIT)
            { SetLastError(ERROR_INVALID_ADDRESS);return nullptr; }
            if(page.State!=MEM_COMMIT || page.Protect!=protection)
            {
                ULONG previous=0;
                if(!VirtualProtectFromApp(part,next-cursor,protection,&previous))return nullptr;
            }
            cursor=next;
        }
        return reinterpret_cast<void*>(start);
    }
    auto* result=VirtualAllocFromApp(address,size,type,PAGE_READWRITE);
    if(result && (type&MEM_COMMIT))
    {
        ULONG previous=0;
        if(!VirtualProtectFromApp(result,size,protection,&previous))return nullptr;
    }
    return result;
}
}
