#include "Emu/RSX/D3D12/D3D12DepthPacking.h"
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>

int main()
{
    constexpr std::size_t count = 1048579;
    std::vector<float> values(count);
    std::mt19937 random(70265);
    for (auto& value : values) value = std::uniform_real_distribution<float>(-0.1f, 1.1f)(random);
    const std::array<float, 8> edges{0.f, 1.f, -1.f, 2.f, 0.5f, 1.f/16777215.f,
        std::nextafter(0.5f,0.f), std::nextafter(1.f,0.f)};
    std::copy(edges.begin(),edges.end(),values.begin());
    std::vector<std::byte> expected(count*4), actual(count*4+16,std::byte{0x7d});
    const auto scalar_start = std::chrono::steady_clock::now();
    for (std::size_t i=0;i<count;++i)
    {
        const auto z=static_cast<std::uint32_t>(std::llround(std::clamp(double(values[i]),0.,1.)*16777215.));
        expected[i*4]=std::byte(z>>16);expected[i*4+1]=std::byte(z>>8);
        expected[i*4+2]=std::byte(z);expected[i*4+3]=std::byte{0};
    }
    const auto vector_start = std::chrono::steady_clock::now();
    // Deliberately unaligned destination, non-multiple-of-four tail.
    d3d12::pack_unorm24_samples(reinterpret_cast<const std::byte*>(values.data()),actual.data()+1,count);
    const auto end = std::chrono::steady_clock::now();
    if(!std::equal(expected.begin(),expected.end(),actual.begin()+1))return 1;
    if(actual.front()!=std::byte{0x7d} || actual[count*4+1]!=std::byte{0x7d})return 2;
    for(std::size_t n=0;n<8;++n)
    {
        std::fill(actual.begin(),actual.end(),std::byte{0x7d});
        d3d12::pack_unorm24_samples(reinterpret_cast<const std::byte*>(values.data()+1),actual.data()+1,n);
        if(!std::equal(expected.begin()+4,expected.begin()+4+n*4,actual.begin()+1))return 3;
        if(actual[n*4+1]!=std::byte{0x7d})return 4;
    }
    std::printf("DEPTH_PACKING_PASS pixels=%zu scalar_ms=%.3f vector_ms=%.3f bit_exact=1\n",count,
        std::chrono::duration<double,std::milli>(vector_start-scalar_start).count(),
        std::chrono::duration<double,std::milli>(end-vector_start).count());
    std::vector<std::byte> raw(count*4+1);
    for(auto& byte:raw)byte=std::byte(random()&255);
    for(bool floating:{false,true})
    {
        for(std::size_t i=0;i<count;++i)
        {
            std::uint32_t z;std::memcpy(&z,raw.data()+1+i*4,4);if(floating)z>>=7;
            expected[i*4]=std::byte(z>>16);expected[i*4+1]=std::byte(z>>8);
            expected[i*4+2]=std::byte(z);expected[i*4+3]=std::byte{0};
        }
        for(std::size_t n:{std::size_t(0),std::size_t(1),std::size_t(3),std::size_t(4),std::size_t(7),count})
        {
            std::fill(actual.begin(),actual.end(),std::byte{0x7d});
            d3d12::pack_raw24_samples(raw.data()+1,actual.data()+1,n,floating);
            if(!std::equal(expected.begin(),expected.begin()+n*4,actual.begin()+1)||actual.front()!=std::byte{0x7d}||actual[n*4+1]!=std::byte{0x7d})return 5;
        }
    }
    for(std::size_t stride:{1u,4u,8u})
    {
        std::vector<std::byte> source(count*stride+1);
        for(auto& byte:source)byte=std::byte(random()&255);
        for(std::size_t i=0;i<count;++i)expected[i]=source[1+i*stride+(stride==1?0:stride==4?3:4)];
        for(std::size_t n:{std::size_t(0),std::size_t(1),std::size_t(15),std::size_t(16),std::size_t(17),count})
        {
            std::fill(actual.begin(),actual.end(),std::byte{0x7d});
            d3d12::unpack_stencil_samples(source.data()+1,actual.data()+1,n,stride);
            if(!std::equal(expected.begin(),expected.begin()+n,actual.begin()+1)||actual.front()!=std::byte{0x7d}||actual[n+1]!=std::byte{0x7d})return 6;
        }
    }
    std::puts("RAW_DEPTH_STENCIL_PACKING_PASS formats=D24,D32F strides=1,4,8 unaligned=1 tails=1 bit_exact=1");
}
