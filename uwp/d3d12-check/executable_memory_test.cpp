#include "util/uwp_executable_memory.h"
#include <atomic>
#include <thread>
#include <vector>
#include <cstring>
#include <cstdio>

int main()
{
#if !defined(_M_X64)
    return 77;
#else
    auto* memory=static_cast<unsigned char*>(VirtualAllocFromApp(nullptr,131072,MEM_RESERVE,PAGE_NOACCESS));
    if(!memory)return 1;
    if(utils::uwp_memory::allocate_executable(memory,4096,MEM_COMMIT,PAGE_EXECUTE_READWRITE)!=memory)return 2;
    // ENDBR64; mov eax,42; ret. Only the test-owned allocation is executed.
    const unsigned char code[]{0xf3,0x0f,0x1e,0xfa,0xb8,42,0,0,0,0xc3};
    std::memcpy(memory,code,sizeof(code));FlushInstructionCache(GetCurrentProcess(),memory,sizeof(code));
    auto function=reinterpret_cast<int(*)()>(memory);
    std::atomic<bool> stop=false,failed=false;
    std::atomic<unsigned long long> calls=0;
    std::thread reader([&]{while(!stop.load()){if(function()!=42)failed=true;++calls;}});
    std::vector<std::thread> writers;
    for(unsigned thread=0;thread<4;++thread)writers.emplace_back([&]
    {
        for(unsigned i=0;i<2000;++i)
        {
            const auto bytes=4096*(1+i%32);
            if(utils::uwp_memory::allocate_executable(memory,bytes,MEM_COMMIT,PAGE_EXECUTE_READWRITE)!=memory)failed=true;
            MEMORY_BASIC_INFORMATION page{};VirtualQuery(memory,&page,sizeof(page));
            if(page.Protect!=PAGE_EXECUTE_READWRITE)failed=true;
        }
    });
    for(auto& writer:writers)writer.join();stop=true;reader.join();
    if(!calls||failed)return 3;
    VirtualFree(memory,0,MEM_RELEASE);
    std::printf("UWP_EXECUTABLE_RECOMMIT_PASS commits=8000 concurrent_calls=%llu permissions_preserved=1\n",calls.load());
    return 0;
#endif
}
