#include "Emu/RSX/D3D12/D3D12GuestPages.h"
#include <map>
#include <cstdio>
#include <stdexcept>
#include <random>
#include <array>
int main()
{
    using P = d3d12::guest_protection;
    std::map<unsigned, P> memory;
    unsigned calls = 0;
    d3d12::guest_pages pages([&](unsigned address, unsigned long long bytes, P mode)
    {
        ++calls;
        for (unsigned long long offset = 0; offset < bytes; offset += 4096) memory[address + unsigned(offset)] = mode;
    });
    const auto require = [](bool ok) { if (!ok) throw std::runtime_error("Guest page protection mismatch"); };
    pages.set(1, 0x1000, 4096 * 1024, P::readonly, false);
    require(calls == 1 && memory.size() == 1024);
    pages.set(1, 0x1000, 4096 * 1024, P::readonly, false);
    require(calls == 1);
    pages.set(2, 0x2000, 4096, P::inaccessible, true);
    require(memory[0x2000] == P::inaccessible);
    pages.remove(1);
    require(memory[0x1000] == P::writable && memory[0x2000] == P::inaccessible && memory[0x3000] == P::writable);
    pages.set(3, 0x2fff, 2, P::readonly, false);
    require(memory[0x2000] == P::inaccessible && memory[0x3000] == P::readonly);
    require(pages.surface_hits(0x2000, 1).size() == 1);
    pages.remove(2);
    require(memory[0x2000] == P::readonly);
    pages.set(3, 0x5000, 4096, P::readonly, false);
    require(memory[0x2000] == P::writable && memory[0x3000] == P::writable && memory[0x5000] == P::readonly);
    pages.clear();
    for (const auto& [address, mode] : memory) require(mode == P::writable);
    // Differential oracle: randomized watch relocation, replacement, removal
    // and clear must match a simple per-page strongest-protection model.
    std::array<P, 64> actual{};
    struct watch { unsigned address=0, size=0; P mode=P::writable; bool present=false; };
    std::array<watch, 32> reference{};
    d3d12::guest_pages random_pages([&](unsigned address, unsigned long long bytes, P mode)
    {
        for (unsigned long long offset=0; offset<bytes; offset+=4096) actual[(address+offset)/4096]=mode;
    });
    std::mt19937 generator(0x12345678);
    for (unsigned iteration=0; iteration<4000; ++iteration)
    {
        const unsigned key=generator()%reference.size();
        if (iteration%101==0) { random_pages.clear(); reference={}; }
        else if (generator()%3==0) { random_pages.remove(key); reference[key].present=false; }
        else
        {
            auto& w=reference[key];w.address=generator()%(63*4096);w.size=1+generator()%(64*4096-w.address);
            w.mode=P(generator()%3);w.present=true;
            random_pages.set(key,w.address,w.size,w.mode,key%2==0);
        }
        for (unsigned page=0;page<64;++page)
        {
            P expected=P::writable;
            for(const auto& w:reference) if(w.present && (w.address&~4095u)<(page+1)*4096 &&
                ((w.address+w.size+4095u)&~4095u)>page*4096 && unsigned(w.mode)>unsigned(expected)) expected=w.mode;
            require(actual[page]==expected);
        }
    }
    // Differential surface-query oracle across ownership/protection changes.
    for(unsigned iteration=0;iteration<4000;++iteration)
    {
        const unsigned key=generator()%reference.size();auto& w=reference[key];
        if(iteration%97==0){random_pages.clear();reference={};}
        else if(generator()%3==0){random_pages.remove(key);w.present=false;}
        else
        {
            w.address=generator()%(63*4096);w.size=1+generator()%(64*4096-w.address);
            w.mode=P(generator()%3);w.present=true;
            random_pages.set(key,w.address,w.size,w.mode,key%2==0);
        }
        const unsigned first=generator()%(64*4096),length=1+generator()%(64*4096-first);
        std::vector<std::uint64_t> expected;
        for(unsigned k=0;k<reference.size();++k)
        {
            const auto& entry=reference[k];
            if(k%2==0 && entry.present && (entry.address&~4095u)<first+length &&
                ((entry.address+entry.size+4095u)&~4095u)>first)expected.push_back(k);
        }
        require(random_pages.surface_hits(first,length)==expected);
    }
    require(random_pages.surface_hits(0xffffffffu,2).empty());
    random_pages.clear();require(random_pages.surface_hits(0,0xffffffffu).empty());
    d3d12::guest_pages spatial([](auto,auto,auto){});
    const std::array<d3d12::guest_pages::range,2> islands{{{0x1000,4096},{0x9000,4096}}};
    spatial.set_surface_ranges(500,islands,P::inaccessible);
    require(spatial.surface_hits(0x2000,4096).empty());
    require(spatial.surface_hits(0x1000,0x9000)==std::vector<std::uint64_t>{500});
    spatial.set_surface_ranges(500,islands,P::readonly);
    require(spatial.surface_hits(0x9000,1)==std::vector<std::uint64_t>{500});
    spatial.set(500,0x1000,4096,P::readonly,false);
    require(spatial.surface_hits(0x1000,0x9000).empty());
    spatial.remove(500);require(spatial.try_claim_exclusive_surface(501,islands));
    require(spatial.surface_hits(0x1000,0x9000)==std::vector<std::uint64_t>{501});
    require(spatial.forget_exclusive_unmapped_range(501,0x1000,4096));
    require(spatial.surface_hits(0x1000,1).empty());
    require(spatial.surface_hits(0x9000,1)==std::vector<std::uint64_t>{501});
    require(spatial.forget_exclusive_unmapped_range(501,0x9000,4096));
    require(spatial.surface_hits(0x9000,1).empty());
    spatial.set(502,0xfffff000u,4096,P::readonly,true);
    require(spatial.surface_hits(0xffffffffu,1)==std::vector<std::uint64_t>{502});
    spatial.clear();require(spatial.surface_hits(0xffffffffu,1).empty());
    std::puts("D3D12_GUEST_PAGES_PASS batching=1024 overlap=preserved idempotent=pass relocation=pass spatial_oracle=4000");
}
