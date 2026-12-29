#pragma once
#include "Emu/RSX/D3D12/D3D12PipelineProperties.h"

inline void pipeline_semantics_gpu_check(ID3D12Device* device,ID3D12CommandQueue* queue)
{
    using Microsoft::WRL::ComPtr;
    using namespace d3d12;
    const auto check=[](bool ok){if(!ok)throw std::runtime_error("Effective PSO changed rendered pixels or planes");};
    ComPtr<ID3DBlob> vs,ps,error,serialized;
    const char* vertex="float4 main(uint i:SV_VertexID):SV_Position{float2 p=float2((i<<1)&2,i&2);return float4(p*2-1,0.4,1);}";
    const char* pixel="float4 main():SV_Target{return float4(0.8,0.25,0.5,0.6);}";
    readback_check(D3DCompile(vertex,strlen(vertex),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&vs,&error));
    readback_check(D3DCompile(pixel,strlen(pixel),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&ps,&error));
    D3D12_ROOT_SIGNATURE_DESC signature{};
    readback_check(D3D12SerializeRootSignature(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&serialized,&error));
    ComPtr<ID3D12RootSignature> root;
    readback_check(device->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),IID_PPV_ARGS(&root)));
    unsigned compared=0;
    for(unsigned mode=0;mode<7;++mode)
    {
        ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
        readback_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
        readback_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
        std::array<ComPtr<ID3D12Resource>,2> colors,depths;
        ComPtr<ID3D12DescriptorHeap> rtvs,dsvs;
        const D3D12_DESCRIPTOR_HEAP_DESC rh{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2},dh{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,2};
        readback_check(device->CreateDescriptorHeap(&rh,IID_PPV_ARGS(&rtvs)));
        readback_check(device->CreateDescriptorHeap(&dh,IID_PPV_ARGS(&dsvs)));
        D3D12_GRAPHICS_PIPELINE_STATE_DESC reference{};
        reference.pRootSignature=root.Get();reference.VS={vs->GetBufferPointer(),vs->GetBufferSize()};reference.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        reference.RasterizerState=CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);reference.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        reference.BlendState=CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        reference.DepthStencilState=CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        auto& blend=reference.BlendState.RenderTarget[0];
        blend.SrcBlend=D3D12_BLEND_SRC_ALPHA;blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp=D3D12_BLEND_OP_SUBTRACT;blend.LogicOp=D3D12_LOGIC_OP_XOR;
        reference.DepthStencilState.DepthEnable=mode==5;
        reference.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS;
        reference.DepthStencilState.StencilEnable=mode==6;
        reference.DepthStencilState.StencilReadMask=0x13;reference.DepthStencilState.StencilWriteMask=0x7f;
        reference.DepthStencilState.FrontFace=reference.DepthStencilState.BackFace={D3D12_STENCIL_OP_REPLACE,D3D12_STENCIL_OP_INCR_SAT,D3D12_STENCIL_OP_DECR_SAT,D3D12_COMPARISON_FUNC_NEVER};
        for(unsigned i=1;i<8;++i)
        {
            reference.BlendState.RenderTarget[i]=reference.BlendState.RenderTarget[0];
            reference.BlendState.RenderTarget[i].BlendEnable=TRUE;
            reference.BlendState.RenderTarget[i].RenderTargetWriteMask=UINT8(i);
        }
        reference.BlendState.IndependentBlendEnable=mode==3;
        if(mode==4){blend.BlendEnable=TRUE;blend.RenderTargetWriteMask=1;}
        reference.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        reference.NumRenderTargets=1;reference.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;
        reference.DSVFormat=DXGI_FORMAT_D24_UNORM_S8_UINT;reference.SampleDesc.Count=1;reference.SampleMask=UINT_MAX;
        auto effective=reference;
        canonicalize_inactive_pipeline_state(effective.BlendState,effective.DepthStencilState,effective.NumRenderTargets);
        const auto heap=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
        const auto color_desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,16,16,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        const auto depth_desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R24G8_TYPELESS,16,16,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        std::array<ComPtr<ID3D12PipelineState>,2> pipelines;
        for(unsigned i=0;i<2;++i)
        {
            readback_check(device->CreateGraphicsPipelineState(i?&effective:&reference,IID_PPV_ARGS(&pipelines[i])));
            readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&color_desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&colors[i])));
            readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&depth_desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&depths[i])));
            const CD3DX12_CPU_DESCRIPTOR_HANDLE r(rtvs->GetCPUDescriptorHandleForHeapStart(),i,device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV));
            const CD3DX12_CPU_DESCRIPTOR_HANDLE d(dsvs->GetCPUDescriptorHandleForHeapStart(),i,device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV));
            device->CreateRenderTargetView(colors[i].Get(),nullptr,r);
            D3D12_DEPTH_STENCIL_VIEW_DESC view{};view.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
            device->CreateDepthStencilView(depths[i].Get(),&view,d);
            const float clear[]{0,0,1,1};commands->ClearRenderTargetView(r,clear,0,nullptr);
            commands->ClearDepthStencilView(d,D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,0.25f,0x9a,0,nullptr);
            commands->SetGraphicsRootSignature(root.Get());commands->SetPipelineState(pipelines[i].Get());
            commands->OMSetRenderTargets(1,&r,FALSE,&d);commands->OMSetStencilRef(0x24);
            const D3D12_VIEWPORT viewport{0,0,16,16,0,1};const D3D12_RECT scissor{0,0,16,16};
            commands->RSSetViewports(1,&viewport);commands->RSSetScissorRects(1,&scissor);
            commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);commands->DrawInstanced(3,1,0,0);
        }
        std::array<readback_request,6> requests;
        const transfer_transform z{16,16,1,transfer_codec::raw24},stencil{16,16,1,transfer_codec::stencil4};
        for(unsigned i=0;i<2;++i)
        {
            requests[i*3]=record_download_plane(device,commands.Get(),colors[i].Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0);
            requests[i*3+1]=record_download_plane(device,commands.Get(),depths[i].Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,0,nullptr,nullptr,&z);
            requests[i*3+2]=record_download_plane(device,commands.Get(),depths[i].Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,1,nullptr,nullptr,&stencil);
        }
        complete_download_planes(device,queue,commands.Get(),requests);
        for(unsigned plane=0;plane<3;++plane)
        {
            const auto before=collect_download_plane(requests[plane]).bytes,after=collect_download_plane(requests[plane+3]).bytes;
            check(before==after);compared+=unsigned(before.size());
            if(plane==0 && mode<4)check(std::to_integer<unsigned>(after[0])>150);
            if(plane==0 && mode>=5)check(after[0]==std::byte{0});
            if(plane==0 && mode==4)check(after[0]!=std::byte{0} && after[2]==std::byte{255} && after[3]==std::byte{255});
            if(plane==2)check(after[0]==std::byte(mode==6?0xa4:0x9a));
        }
    }
    std::printf("PIPELINE_SEMANTICS_GPU_PASS modes=7 byte_comparisons=%u disabled_blend_depth_stencil_unused_targets=equivalent active_controls=preserved\n",compared);
}
