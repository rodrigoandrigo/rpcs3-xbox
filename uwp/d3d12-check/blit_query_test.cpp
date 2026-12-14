#include "Emu/RSX/D3D12/D3D12Blit.h"
#include "Emu/RSX/D3D12/D3D12Queries.h"
#include "Emu/RSX/D3D12/D3D12CommandSegments.h"
#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <cstdio>
using Microsoft::WRL::ComPtr;
using namespace d3d12;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int main()
{
 try
 {
    ComPtr<ID3D12Debug> debug;readback_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));debug->EnableDebugLayer();
    auto [device,queue]=create_uwp_device();ComPtr<ID3D12InfoQueue> validation;readback_check(device.As(&validation));
    struct recorder {ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;};
    const auto make_commands=[&]{recorder r;readback_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&r.allocator)));readback_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,r.allocator.Get(),nullptr,IID_PPV_ARGS(&r.commands)));return r;};
    const auto texture=[&](DXGI_FORMAT format,UINT w,UINT h){ComPtr<ID3D12Resource> r;auto d=CD3DX12_RESOURCE_DESC::Tex2D(format,w,h,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&r)));return r;};
    query_pool queries;queries.init(device.Get());blit_pipelines cache;unsigned checked=0;
    for(auto format:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_B8G8R8A8_UNORM})
    {
        auto source=texture(format,16,16),destination=texture(format,32,32),copy=texture(format,32,32);
        auto a=make_commands(),b=make_commands();
        std::vector<std::byte> pixels(16*16*4);
        for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x){const unsigned i=(y*16+x)*4;pixels[i]=std::byte(x*13);pixels[i+1]=std::byte(y*11);pixels[i+2]=std::byte((x+y)*7);pixels[i+3]=std::byte(37+x*3);}
        auto upload=restore_surface(device.Get(),a.commands.Get(),source.Get(),format,pixels);
        auto visible=queries.begin(a.commands.Get());
        auto scaled=gpu_blit(device.Get(),a.commands.Get(),source.Get(),destination.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,16,16},{0,0,32,32},{0,0,32,32},false,cache);
        queries.end(a.commands.Get(),visible);
        auto hidden=queries.begin(b.commands.Get());
        auto clipped=gpu_blit(device.Get(),b.commands.Get(),source.Get(),copy.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,16,16},{0,0,32,32},{0,0,0,0},false,cache);
        queries.end(b.commands.Get(),hidden);
        readback_check(a.commands->Close());readback_check(b.commands->Close());
        command_segments segments;segments.submit(queue.Get(),a.commands.Get(),nullptr,nullptr,[&](auto lists,UINT count){queries.submitted(queue.Get(),lists,count);});
        require(visible->fence!=0 && hidden->fence==0,"A prefix submission incorrectly completed a pending tail query");
        queries.wait(visible);require(queries.read(visible)==1024,"Visible samples were not counted accurately");
        segments.submit(queue.Get(),b.commands.Get(),nullptr,nullptr,[&](auto lists,UINT count){queries.submitted(queue.Get(),lists,count);});queries.wait(hidden);require(queries.read(hidden)==0,"Clipped samples must be zero");
        auto r=make_commands();auto bytes=download_plane(device.Get(),queue.Get(),r.commands.Get(),destination.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0).bytes;
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x)for(unsigned c=0;c<4;++c)require(bytes[(y*32+x)*4+c]==pixels[((y/2)*16+x/2)*4+c],"Nearest scaling changed RGB or guest alpha");
        auto c=make_commands();
        auto exact=gpu_blit(device.Get(),c.commands.Get(),destination.Get(),copy.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,32,32},{0,0,32,32},{0,0,32,32},false,cache);
        auto self=gpu_blit(device.Get(),c.commands.Get(),copy.Get(),copy.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,16,16},{8,8,16,16},{8,8,24,24},false,cache);
        // Clipped, linearly filtered transfer also exercises a cached pipeline.
        auto linear=gpu_blit(device.Get(),c.commands.Get(),source.Get(),destination.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,16,16},{0,0,32,32},{8,8,24,24},true,cache);
        auto result=download_plane(device.Get(),queue.Get(),c.commands.Get(),copy.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0).bytes;
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x)for(unsigned channel=0;channel<4;++channel)
        {const bool inside=x>=8&&x<24&&y>=8&&y<24;const auto sx=inside?x-8:x,sy=inside?y-8:y;require(result[(y*32+x)*4+channel]==bytes[(sy*32+sx)*4+channel],"Overlapping self-blit failed to snapshot source or preserve clip");}
        checked+=32*32*4*2;
        auto verify=make_commands();auto filtered=download_plane(device.Get(),queue.Get(),verify.commands.Get(),destination.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0).bytes;
        require(filtered[0]==bytes[0] && filtered[3]==bytes[3],"Clipped blit overwrote pixels outside its rectangle");
        require(filtered[(9*32+9)*4]!=bytes[(9*32+9)*4],"Linear filtering had no actual effect");

        if(format==DXGI_FORMAT_R8G8B8A8_UNORM)
        {
            auto packed=texture(DXGI_FORMAT_B5G6R5_UNORM,32,32),unpacked=texture(DXGI_FORMAT_R8G8B8A8_UNORM,32,32);
            auto cv=make_commands();
            auto p565=gpu_blit(device.Get(),cv.commands.Get(),source.Get(),packed.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,16,16},{0,0,32,32},{0,0,32,32},false,cache);
            auto p8888=gpu_blit(device.Get(),cv.commands.Get(),packed.Get(),unpacked.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,32,32},{0,0,32,32},{0,0,32,32},false,cache);
            const auto converted=download_plane(device.Get(),queue.Get(),cv.commands.Get(),unpacked.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0).bytes;
            for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x)for(unsigned channel=0;channel<4;++channel)
            {
                const int input=std::to_integer<unsigned>(pixels[((y/2)*16+x/2)*4+channel]);const float levels=channel==1?63.f:31.f;
                const int expected=channel==3?255:int(std::round(std::round(input*levels/255.f)*255.f/levels));
                require(std::abs(int(std::to_integer<unsigned>(converted[(y*32+x)*4+channel]))-expected)<=1,"RGB565 GPU conversion is incorrect");
            }
        }
        // An empty interval still resolves to zero. Stress multiple query pages,
        // discards and retention before the associated submission fence.
        auto stress=make_commands();std::vector<query_pool::ticket> tickets;
        for(unsigned i=0;i<600;++i){auto t=queries.begin(stress.commands.Get());queries.end(stress.commands.Get(),t);tickets.push_back(t);}
        readback_check(stress.commands->Close());ID3D12CommandList* all[]{stress.commands.Get()};queue->ExecuteCommandLists(1,all);queries.submitted(queue.Get(),all,1);
        queries.wait(tickets.back());for(const auto& t:tickets)require(queries.read(t)==0,"Reused query slot had stale samples");
    }

    // Actual depth rejection, rather than a boolean/always-visible substitute.
    auto zcmd=make_commands();auto color=texture(DXGI_FORMAT_R8G8B8A8_UNORM,32,32);
    auto zd=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_D32_FLOAT,32,32,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    CD3DX12_HEAP_PROPERTIES zh(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> depth;
    readback_check(device->CreateCommittedResource(&zh,D3D12_HEAP_FLAG_NONE,&zd,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&depth)));
    ComPtr<ID3D12DescriptorHeap> rt,ds;D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1,D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
    readback_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rt)));hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;readback_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&ds)));
    auto rth=rt->GetCPUDescriptorHandleForHeapStart(),dsh=ds->GetCPUDescriptorHandleForHeapStart();device->CreateRenderTargetView(color.Get(),nullptr,rth);device->CreateDepthStencilView(depth.Get(),nullptr,dsh);
    ComPtr<ID3D12RootSignature> root;ComPtr<ID3DBlob> blob,error,vs,ps;D3D12_ROOT_SIGNATURE_DESC rs{};
    readback_check(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error));readback_check(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
    const char* zv="float4 main(uint i:SV_VertexID):SV_POSITION{return float4(float2((i<<1)&2,i&2)*float2(2,-2)+float2(-1,1),0.5,1);}";
    const char* zp="float4 main():SV_TARGET{return float4(1,0,0,1);}";
    readback_check(D3DCompile(zv,strlen(zv),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&vs,&error));readback_check(D3DCompile(zp,strlen(zp),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&ps,&error));
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=root.Get();p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
    p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;p.RasterizerState.DepthClipEnable=TRUE;
    p.DepthStencilState.DepthEnable=TRUE;p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS;
    p.DepthStencilState.FrontFace=p.DepthStencilState.BackFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
    auto& blend=p.BlendState.RenderTarget[0];blend.SrcBlend=blend.SrcBlendAlpha=D3D12_BLEND_ONE;blend.DestBlend=blend.DestBlendAlpha=D3D12_BLEND_ZERO;blend.BlendOp=blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;blend.RenderTargetWriteMask=15;
    p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;p.NumRenderTargets=1;p.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;p.DSVFormat=DXGI_FORMAT_D32_FLOAT;p.SampleDesc.Count=1;p.SampleMask=UINT_MAX;
    ComPtr<ID3D12PipelineState> zps;readback_check(device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&zps)));
    auto* z=zcmd.commands.Get();z->SetGraphicsRootSignature(root.Get());z->SetPipelineState(zps.Get());z->OMSetRenderTargets(1,&rth,FALSE,&dsh);D3D12_VIEWPORT viewport{0,0,32,32,0,1};D3D12_RECT rect{0,0,32,32};z->RSSetViewports(1,&viewport);z->RSSetScissorRects(1,&rect);z->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    z->ClearDepthStencilView(dsh,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);auto front=queries.begin(z);z->DrawInstanced(3,1,0,0);queries.end(z,front);
    z->ClearDepthStencilView(dsh,D3D12_CLEAR_FLAG_DEPTH,0,0,0,nullptr);auto behind=queries.begin(z);z->DrawInstanced(3,1,0,0);queries.end(z,behind);
    readback_check(z->Close());ID3D12CommandList* zl[]{z};queue->ExecuteCommandLists(1,zl);queries.submitted(queue.Get(),zl,1);queries.wait(behind);
    require(queries.read(front)==1024 && queries.read(behind)==0,"Hardware depth occlusion is incorrect");
    unsigned errors=0;
    for(UINT64 i=0;i<validation->GetNumStoredMessages();++i){SIZE_T size=0;validation->GetMessage(i,nullptr,&size);std::vector<char> data(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(data.data());validation->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR){++errors;std::fprintf(stderr,"SDK: %s\n",m->pDescription);}}
    require(errors==0,"D3D12 debug layer rejected blit/query commands");
    std::printf("BLIT_QUERY_GPU_PASS: %u RGB/alpha comparisons, RGBA/BGRA/RGB565, nearest/linear/clip/self-copy, 1206 queries, depth-visible=1024 depth-occluded=0, prefix/tail fences, SDK errors=%u\n",checked,errors);
    return 0;
 }
 catch(const std::exception& e){std::fprintf(stderr,"BLIT_QUERY_GPU_FAIL: %s\n",e.what());return 1;}
}
