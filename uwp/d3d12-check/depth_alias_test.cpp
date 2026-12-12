#include "Emu/RSX/D3D12/D3D12ResourceStates.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12FormatAlias.h"
#include "Emu/RSX/D3D12/D3D12Readback.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include "Emu/RSX/D3D12/D3D12ShaderSplat.h"
#include <bit>
#include <cstdio>
using Microsoft::WRL::ComPtr;

int main(int argc, char**)
{
    try
    {
        auto [device,queue]=d3d12::create_uwp_device();
        d3d12::alias_pipelines cache;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> commands;
        d3d12::alias_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
        d3d12::alias_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
        d3d12::alias_check(commands->Close());
        ComPtr<ID3D12DescriptorHeap> views;
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1};
        d3d12::alias_check(device->CreateDescriptorHeap(&heap_desc,IID_PPV_ARGS(&views)));
        const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
        unsigned cases=0;
        for (bool floating:{false,true})
        for (float z:{0.f,.03181f,.5f,1.f})
        for (UINT stencil:{0u,37u,255u})
        {
            d3d12::alias_check(allocator->Reset());
            d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
            auto desc=CD3DX12_RESOURCE_DESC::Tex2D(floating?DXGI_FORMAT_R32G8X24_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS,
                7,5,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
            ComPtr<ID3D12Resource> source;
            d3d12::alias_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&source)));
            D3D12_DEPTH_STENCIL_VIEW_DESC view{};
            view.Format=floating?DXGI_FORMAT_D32_FLOAT_S8X24_UINT:DXGI_FORMAT_D24_UNORM_S8_UINT;
            view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
            device->CreateDepthStencilView(source.Get(),&view,views->GetCPUDescriptorHandleForHeapStart());
            commands->ClearDepthStencilView(views->GetCPUDescriptorHandleForHeapStart(),D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,z,UINT8(stencil),0,nullptr);
            auto alias=d3d12::make_format_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,d3d12::format_alias::depth24_to_rgba8,cache);
            auto data=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),alias->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
            const UINT packed=floating?(std::bit_cast<UINT>(z)>>7)&0xffffff:UINT(double(z)*16777215.+.5);
            const UINT expected[]{(packed>>8)&255,packed&255,stencil,(packed>>16)&255};
            for (unsigned pixel=0;pixel<35;++pixel) for (unsigned c=0;c<4;++c)
                if (std::to_integer<UINT>(data.bytes[pixel*4+c])!=expected[c])
                    throw std::runtime_error("Depth alias lost depth bits, stencil or row alignment");
            if (cases==0)
            {
                const std::string shader=(argc>1?std::string("#define _select lerp\n"):std::string(d3d12::conditional_select))+R"(
cbuffer Input:register(b0){uint4 bits;}
RWTexture2D<float4> target:register(u0);
[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID) {
 uint w,h;target.GetDimensions(w,h);if(p.x>=w||p.y>=h)return;
 float4 a=float4(asfloat(bits.x),.25,asfloat(bits.y),1.);
 float4 b=float4(1.,asfloat(bits.y),.5,asfloat(bits.x));
 target[p.xy]=_select(a,b,(uint4(bits.z,bits.z,bits.z,bits.z)&uint4(1,2,4,8))!=0);
})";
                ComPtr<ID3DBlob> code,errors;
                d3d12::alias_check(D3DCompile(shader.data(),shader.size(),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&errors));
                D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=cache.root.Get();pd.CS={code->GetBufferPointer(),code->GetBufferSize()};
                ComPtr<ID3D12PipelineState> pipeline;
                d3d12::alias_check(device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&pipeline)));
                d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
                d3d12::alias_transition(commands.Get(),alias->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                auto* descriptors=alias->descriptors.Get();commands->SetDescriptorHeaps(1,&descriptors);
                commands->SetComputeRootSignature(cache.root.Get());commands->SetPipelineState(pipeline.Get());
                commands->SetComputeRootDescriptorTable(0,descriptors->GetGPUDescriptorHandleForHeapStart());
                const UINT bits[]{0x7fc00001,0x7f800000,5,0};commands->SetComputeRoot32BitConstants(1,4,bits,0);
                commands->Dispatch(1,1,1);
                auto selected=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),alias->image.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,0);
                const UINT selected_expected[]{255,64,128,255};
                for(unsigned pixel=0;pixel<35;++pixel) for(unsigned c=0;c<4;++c)
                    if(std::to_integer<UINT>(selected.bytes[pixel*4+c])!=selected_expected[c])
                        throw std::runtime_error("Conditional selection propagated rejected NaN/Inf");
                std::puts("D3D12_CONDITIONAL_SELECT_PASS");
            }
            ++cases;
        }
        std::printf("D3D12_DEPTH_ALIAS_PASS cases=%u\n",cases);
        return 0;
    }
    catch(const std::exception& error) {std::fprintf(stderr,"%s\n",error.what());return 1;}
}
