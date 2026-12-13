#include "Emu/RSX/D3D12/D3D12ResourceStates.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12FormatAlias.h"
#include "Emu/RSX/D3D12/D3D12Readback.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include "Emu/RSX/D3D12/D3D12ShaderSplat.h"
#include "Emu/RSX/D3D12/D3D12FeedbackCache.h"
#include "Emu/RSX/D3D12/D3D12VolumeAlias.h"
#include <d3d12sdklayers.h>
#include <bit>
#include <cstdio>
using Microsoft::WRL::ComPtr;

int main(int argc, char**)
{
    try
    {
        ComPtr<ID3D12Debug> debug;
        if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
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
            if (cases%12==1)
            {
                d3d12::format_alias_cache converted;
                converted.store(source.Get(),alias);
                ComPtr<ID3D12Resource> unrelated;
                d3d12::alias_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&unrelated)));
                d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
                device->CreateDepthStencilView(unrelated.Get(),&view,views->GetCPUDescriptorHandleForHeapStart());
                commands->ClearDepthStencilView(views->GetCPUDescriptorHandleForHeapStart(),D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,.75f,17,0,nullptr);
                auto unrelated_alias=d3d12::make_format_alias(device.Get(),commands.Get(),unrelated.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,d3d12::format_alias::depth24_to_rgba8,cache);
                auto unrelated_pixels=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),unrelated_alias->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
                converted.store(unrelated.Get(),unrelated_alias);
                device->CreateDepthStencilView(source.Get(),&view,views->GetCPUDescriptorHandleForHeapStart());
                auto* cached=converted.find(source.Get());
                if(cached!=alias->image.Get())throw std::runtime_error("Converted alias cache miss");
                d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
                auto reused=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),cached,D3D12_RESOURCE_STATE_GENERIC_READ,0);
                if(reused.bytes!=data.bytes)throw std::runtime_error("Converted alias reuse changed pixels");
                converted.invalidate(source.Get());
                if(converted.find(source.Get()))throw std::runtime_error("Converted alias survived source write");
                if(converted.find(unrelated.Get())!=unrelated_alias->image.Get())throw std::runtime_error("Unrelated conversion was invalidated");
                d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
                commands->ClearDepthStencilView(views->GetCPUDescriptorHandleForHeapStart(),D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,1.f,255,0,nullptr);
                auto updated=d3d12::make_format_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,d3d12::format_alias::depth24_to_rgba8,cache,converted.recycle(source.Get()));
                if(updated->image.Get()!=alias->image.Get() || updated->descriptors.Get()!=alias->descriptors.Get() || updated->planes.Get()!=alias->planes.Get())throw std::runtime_error("Converted alias allocation was not recycled");
                converted.store(source.Get(),updated);
                auto changed=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),converted.find(source.Get()),D3D12_RESOURCE_STATE_GENERIC_READ,0);
                const UINT new_packed=floating?(std::bit_cast<UINT>(1.f)>>7)&0xffffff:0xffffff;
                const UINT new_expected[]{(new_packed>>8)&255,new_packed&255,255,(new_packed>>16)&255};
                for(unsigned pixel=0;pixel<35;++pixel)for(unsigned channel=0;channel<4;++channel)
                    if(std::to_integer<UINT>(changed.bytes[pixel*4+channel])!=new_expected[channel])throw std::runtime_error("Converted alias stale after clear");
                d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
                auto unchanged=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),converted.find(unrelated.Get()),D3D12_RESOURCE_STATE_GENERIC_READ,0);
                if(unchanged.bytes!=unrelated_pixels.bytes)throw std::runtime_error("Unrelated conversion pixels changed");
                converted.invalidate_all();if(converted.find(source.Get())||converted.find(unrelated.Get()))throw std::runtime_error("Alias survived global invalidation");
                converted.clear();
                std::puts("D3D12_CONVERTED_ALIAS_CACHE_PASS exact_reuse=pass write_invalidation=pass clear_pixels=pass unrelated_pixels=pass");
            }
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
        for (auto format:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_B8G8R8A8_UNORM})
        {
            const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(format,3,6,1,1);
            if(!d3d12::volume_alias_supported(desc,3,2,3,12,12) ||
                d3d12::volume_alias_supported(desc,3,2,3,16,12) ||
                d3d12::volume_alias_supported(desc,3,3,3,12,12))throw std::runtime_error("Volume eligibility failed");
            d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
            ComPtr<ID3D12Resource> source,upload;
            d3d12::alias_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&source)));
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT64 size=0;
            device->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&size);
            auto buffer=CD3DX12_RESOURCE_DESC::Buffer(size);const CD3DX12_HEAP_PROPERTIES host(D3D12_HEAP_TYPE_UPLOAD);
            d3d12::alias_check(device->CreateCommittedResource(&host,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)));
            void* mapped=nullptr;d3d12::alias_check(upload->Map(0,nullptr,&mapped));std::memset(mapped,0,static_cast<size_t>(size));
            std::vector<std::byte> expected(3*6*4);
            for(unsigned row=0;row<6;++row)for(unsigned x=0;x<12;++x)
            {const auto value=std::byte((row*37+x*11)&255);expected[row*12+x]=value;static_cast<std::byte*>(mapped)[row*footprint.Footprint.RowPitch+x]=value;}
            upload->Unmap(0,nullptr);
            const CD3DX12_TEXTURE_COPY_LOCATION target(source.Get(),0), input(upload.Get(),footprint);
            commands->CopyTextureRegion(&target,0,0,0,&input,nullptr);
            d3d12::alias_transition(commands.Get(),source.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_GENERIC_READ);
            auto volume=d3d12::make_volume_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,3,2,3);
            auto data=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),volume->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
            if(data.bytes!=expected)throw std::runtime_error("GPU volume alias changed bytes or slice order");
        }
        std::puts("D3D12_VOLUME_ALIAS_PASS rgba=pass bgra=pass slices=3 padding=pass fallback=pass");
        {
            auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,3,2,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            ComPtr<ID3D12Resource> source;d3d12::alias_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&source)));
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1};ComPtr<ID3D12DescriptorHeap> rtvs;
            d3d12::alias_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtvs)));device->CreateRenderTargetView(source.Get(),nullptr,rtvs->GetCPUDescriptorHandleForHeapStart());
            std::shared_ptr<d3d12::aliased_image> previous;
            for(unsigned iteration=0;iteration<2;++iteration)
            {
                d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
                const float color[]{0.f,(iteration?64.f:60.f)/255.f,0.f,(iteration?60.f:56.f)/255.f};
                commands->ClearRenderTargetView(rtvs->GetCPUDescriptorHandleForHeapStart(),color,0,nullptr);
                auto converted=d3d12::make_format_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,d3d12::format_alias::rgba8_to_xy16f,cache,previous);
                if(previous && (previous->image.Get()!=converted->image.Get() || previous->descriptors.Get()!=converted->descriptors.Get()))throw std::runtime_error("Half alias did not recycle immutable allocation");
                auto data=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),converted->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
                for(unsigned pixel=0;pixel<6;++pixel)
                {
                    float value[2];std::memcpy(value,data.bytes.data()+pixel*8,8);
                    if(value[0]!=(iteration?1.f:.5f) || value[1]!=(iteration?2.f:1.f))throw std::runtime_error("Half alias stale or changed packed bits");
                }
                previous=converted;
            }
            std::puts("D3D12_HALF_ALIAS_RECYCLE_PASS immutable_descriptors=pass changed_pixels=pass");
        }
        ComPtr<ID3D12InfoQueue> messages;
        if(SUCCEEDED(device.As(&messages)))
        {
            for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i)
            {
                SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<std::byte> storage(size);
                auto* message=reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                d3d12::alias_check(messages->GetMessage(i,message,&size));
                if(message->Severity==D3D12_MESSAGE_SEVERITY_ERROR || message->Severity==D3D12_MESSAGE_SEVERITY_CORRUPTION)
                    throw std::runtime_error(message->pDescription);
            }
            std::puts("D3D12_ALIAS_SDK_VALIDATION_PASS errors=0");
        }
        std::printf("D3D12_DEPTH_ALIAS_PASS cases=%u\n",cases);
        return 0;
    }
    catch(const std::exception& error) {std::fprintf(stderr,"%s\n",error.what());return 1;}
}
