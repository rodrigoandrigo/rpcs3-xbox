#include "Emu/RSX/D3D12/D3D12ResourceStates.h"
#include "Emu/RSX/D3D12/D3D12MaskedClear.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12Readback.h"
#include <cstdio>
#include <cmath>
using Microsoft::WRL::ComPtr;

int main(int argc, char**)
{
    try
    {
        auto [device,queue]=d3d12::create_uwp_device();
        d3d12::masked_clear_cache cache;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> commands;
        winrt::check_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
        winrt::check_hresult(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
        winrt::check_hresult(commands->Close());
        const auto reset=[&]
        {
            winrt::check_hresult(allocator->Reset());
            winrt::check_hresult(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
        };
        const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
        const D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1};
        ComPtr<ID3D12DescriptorHeap> rtv;
        winrt::check_hresult(device->CreateDescriptorHeap(&rtv_desc,IID_PPV_ARGS(&rtv)));
        const auto color_desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,8,8,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        ComPtr<ID3D12Resource> color_image;
        winrt::check_hresult(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&color_desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&color_image)));
        const auto color_view=rtv->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(color_image.Get(),nullptr,color_view);
        const std::array<float,4> initial{.25f,.5f,.75f,1.f},replacement{1.f,0.f,.5f,.25f};
        unsigned cases=0;
        bool sampled=false;
        for (UINT mask=0;mask<16;++mask)
        for (bool partial:{false,true})
        {
            reset();
            if (sampled)
            {
                const auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(color_image.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
                commands->ResourceBarrier(1,&barrier);
            }
            commands->ClearRenderTargetView(color_view,initial.data(),0,nullptr);
            const D3D12_RECT rect=partial?D3D12_RECT{2,2,6,6}:D3D12_RECT{0,0,8,8};
            if (argc>1 && mask) commands->ClearRenderTargetView(color_view,replacement.data(),1,&rect);
            else d3d12::record_masked_clear(cache,device.Get(),commands.Get(),color_view,color_desc.Format,1,8,8,rect,mask,replacement);
            const auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(color_image.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commands->ResourceBarrier(1,&barrier);
            winrt::check_hresult(commands->Close());
            ID3D12CommandList* lists[]{commands.Get()};queue->ExecuteCommandLists(1,lists);
            const auto frame=d3d12::readback_uwp_frame(device.Get(),queue.Get(),color_image.Get());
            sampled=true;
            for (UINT y=0;y<8;++y) for (UINT x=0;x<8;++x) for (UINT c=0;c<4;++c)
            {
                const bool inside=x>=UINT(rect.left)&&x<UINT(rect.right)&&y>=UINT(rect.top)&&y<UINT(rect.bottom);
                const UINT rgba=c==0?2:c==2?0:c;
                const auto expected=static_cast<unsigned>(std::lround((inside&&(mask&(1u<<rgba))?replacement[rgba]:initial[rgba])*255.f));
                if (frame.pixels[(y*8+x)*4+c]!=expected)
                    throw std::runtime_error("Masked color clear modified a protected channel or rectangle");
            }
            ++cases;
        }
        const D3D12_DESCRIPTOR_HEAP_DESC dsv_desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1};
        ComPtr<ID3D12DescriptorHeap> dsv;
        winrt::check_hresult(device->CreateDescriptorHeap(&dsv_desc,IID_PPV_ARGS(&dsv)));
        for (const auto depth_format:{DXGI_FORMAT_D24_UNORM_S8_UINT,DXGI_FORMAT_D32_FLOAT_S8X24_UINT})
        {
        const auto depth_desc=CD3DX12_RESOURCE_DESC::Tex2D(depth_format,8,8,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        ComPtr<ID3D12Resource> depth;
        winrt::check_hresult(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&depth_desc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&depth)));
        const auto depth_view=dsv->GetCPUDescriptorHandleForHeapStart();
        device->CreateDepthStencilView(depth.Get(),nullptr,depth_view);
        for (UINT mask:{0u,1u,15u,85u,170u,240u,255u})
        for (bool partial:{false,true})
        {
            reset();
            commands->ClearDepthStencilView(depth_view,D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,.375f,0xa5,0,nullptr);
            const auto original_depth=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,0);
            reset();
            const D3D12_RECT rect=partial?D3D12_RECT{2,2,6,6}:D3D12_RECT{0,0,8,8};
            d3d12::record_masked_clear(cache,device.Get(),commands.Get(),depth_view,depth_desc.Format,1,8,8,rect,0,{},mask,0x3c);
            const auto plane=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,1);
            const auto stride=plane.row_bytes/8;
            const auto component=stride==1?0:stride==4?3:4;
            if (component>=stride) throw std::runtime_error("Unsupported stencil readback stride");
            for (UINT y=0;y<8;++y) for (UINT x=0;x<8;++x)
            {
                const bool inside=x>=UINT(rect.left)&&x<UINT(rect.right)&&y>=UINT(rect.top)&&y<UINT(rect.bottom);
                const auto expected=inside?((0xa5&~mask)|(0x3c&mask)):0xa5;
                if (std::to_integer<unsigned>(plane.bytes[y*plane.row_bytes+x*stride+component])!=expected)
                    throw std::runtime_error("Masked stencil clear modified protected bits or rectangle");
            }
            reset();
            const auto preserved_depth=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,0);
            const std::uint32_t depth_bits=depth_format==DXGI_FORMAT_D24_UNORM_S8_UINT?0x00ffffffu:0xffffffffu;
            for (UINT y=0;y<8;++y) for (UINT x=0;x<8;++x)
            {
                std::uint32_t before,after;
                std::memcpy(&before,original_depth.bytes.data()+y*original_depth.row_bytes+x*(original_depth.row_bytes/8),4);
                std::memcpy(&after,preserved_depth.bytes.data()+y*preserved_depth.row_bytes+x*(preserved_depth.row_bytes/8),4);
                if ((before^after)&depth_bits) throw std::runtime_error("Masked stencil clear modified depth");
            }
            ++cases;
        }
        }
        std::printf("D3D12_MASKED_CLEAR_PASS cases=%u: channel masks, stencil masks, full/scissored rectangles\n",cases);
        return 0;
    }
    catch (const winrt::hresult_error& e) {std::fprintf(stderr,"Masked clear HRESULT %08x\n",unsigned(e.code().value));}
    catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());}
    return 1;
}
