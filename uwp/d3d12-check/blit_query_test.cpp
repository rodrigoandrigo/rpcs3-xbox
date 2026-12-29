#include "Emu/RSX/D3D12/D3D12Blit.h"
#include "Emu/RSX/D3D12/D3D12Queries.h"
#include "Emu/RSX/D3D12/D3D12CommandSegments.h"
#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12ClearLoad.h"
#include "Emu/RSX/D3D12/D3D12MaskedClear.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <cstdio>
#include "pipeline_semantics_gpu.h"
#include "Emu/RSX/D3D12/D3D12SurfaceReadbackBatch.h"
using Microsoft::WRL::ComPtr;
using namespace d3d12;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int main(int argc,char** argv)
{
 try
 {
    ComPtr<ID3D12Debug> debug;readback_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));debug->EnableDebugLayer();
    auto [device,queue]=create_uwp_device();ComPtr<ID3D12InfoQueue> validation;readback_check(device.As(&validation));
    // Capabilities are immutable per device, including negative feature bits.
    format_contract::cache_for(nullptr);
    for(auto format:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R8G8_B8G8_UNORM})
    {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT raw{format};
        const auto hr=device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&raw,sizeof(raw));
        const auto a=format_contract::query(device.Get(),format),b=format_contract::query(device.Get(),format);
        require(a.status==hr && b.status==hr && a.support1==b.support1 && a.support2==b.support2,"Format capability cache changed result");
        if(SUCCEEDED(hr))require(a.support1==UINT(raw.Support1)&&a.support2==UINT(raw.Support2),"Cached capabilities differ from driver");
    }
    const auto hits=format_contract::feature_cache_hits;
    for(unsigned samples:{1,2,4,8})
    {
        const auto a=format_contract::query_samples(device.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,samples);
        const auto b=format_contract::query_samples(device.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,samples);
        require(a.quality_levels==b.quality_levels && SUCCEEDED(a.status)==SUCCEEDED(b.status),"Sample cache changed support");
    }
    auto geometry=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R24G8_TYPELESS,37,19,3,2);
    require(format_contract::subresource_count(device.Get(),geometry)==12,"Cached planes lost mip/array geometry");
    geometry.MipLevels=1;geometry.DepthOrArraySize=1;
    require(format_contract::subresource_count(device.Get(),geometry)==2,"Plane cache reused complete resource count");
    require(format_contract::feature_cache_hits>=hits+5,"Capabilities were queried repeatedly");
    const auto queries_before_reset=format_contract::feature_queries;
    format_contract::cache_for(nullptr);
    (void)format_contract::query(device.Get(),DXGI_FORMAT_R8G8B8A8_UNORM);
    require(format_contract::feature_queries==queries_before_reset+1,"Old device cache survived reset");
    std::puts("FORMAT_FEATURE_CACHE_PASS: driver equivalence, sample counts, plane/mip/array geometry, identity reset");
    struct recorder {ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;};
    const auto make_commands=[&]{recorder r;readback_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&r.allocator)));readback_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,r.allocator.Get(),nullptr,IID_PPV_ARGS(&r.commands)));return r;};
    const auto texture=[&](DXGI_FORMAT format,UINT w,UINT h){ComPtr<ID3D12Resource> r;auto d=CD3DX12_RESOURCE_DESC::Tex2D(format,w,h,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&r)));return r;};
    const bool batch_resolves=!(argc>1 && std::strcmp(argv[1],"--immediate-query-resolve")==0);
    query_pool queries;queries.init(device.Get(),batch_resolves);blit_pipelines cache;unsigned checked=0;
    // Compare load-then-clear with load elision on real GPU images. Partial
    // masks and scissor rectangles must retain the untouched blue contents.
    unsigned clear_checked=0;
    for(auto format:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_B8G8R8A8_UNORM})
    for(unsigned mode=0;mode<3;++mode)
    {
        auto reference=texture(format,16,16),optimized=texture(format,16,16);auto draw=make_commands();
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2,D3D12_DESCRIPTOR_HEAP_FLAG_NONE};ComPtr<ID3D12DescriptorHeap> views;
        readback_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)));
        auto first=views->GetCPUDescriptorHandleForHeapStart(),second=first;second.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        device->CreateRenderTargetView(reference.Get(),nullptr,first);device->CreateRenderTargetView(optimized.Get(),nullptr,second);
        const float old_color[]{0,0,1,1};const std::array<float,4> new_color{1,0.5f,0.25f,1};
        const D3D12_RECT rect=mode==1?D3D12_RECT{3,2,12,14}:D3D12_RECT{0,0,16,16};
        const bool skip=clear_replaces_guest_load(optimized->GetDesc(),16,16,rect,mode!=2,false,0);
        require(skip==(mode==0),"Clear elision lost untouched color channels or pixels");
        draw.commands->ClearRenderTargetView(first,old_color,0,nullptr);
        if(!skip)draw.commands->ClearRenderTargetView(second,old_color,0,nullptr);
        masked_clear_cache masked;
        for(const auto handle:{first,second})
            if(mode==2)record_masked_clear(masked,device.Get(),draw.commands.Get(),handle,format,1,16,16,rect,5,new_color);
            else draw.commands->ClearRenderTargetView(handle,new_color.data(),1,&rect);
        const auto expected=download_plane(device.Get(),queue.Get(),draw.commands.Get(),reference.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0);
        auto read=make_commands();const auto actual=download_plane(device.Get(),queue.Get(),read.commands.Get(),optimized.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0);
        require(actual.bytes==expected.bytes,"Full/partial/masked clear differs after load elision");clear_checked+=static_cast<unsigned>(actual.bytes.size());
    }
    for(const auto format:{DXGI_FORMAT_R16_TYPELESS,DXGI_FORMAT_R24G8_TYPELESS,DXGI_FORMAT_R32G8X24_TYPELESS})
    for(UINT samples:{1u,2u,4u})
    {
        const auto d=CD3DX12_RESOURCE_DESC::Tex2D(format,16,16,1,1,samples,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        require(clear_replaces_guest_load(d,16,16,{0,0,16,16},false,true,255),"Full Z/S clear could not replace a load");
        require(!clear_replaces_guest_load(d,16,16,{0,0,15,16},false,true,255),"Clipped depth clear discarded guest pixels");
        if(format!=DXGI_FORMAT_R16_TYPELESS)
            require(!clear_replaces_guest_load(d,16,16,{0,0,16,16},false,true,15) &&
                    !clear_replaces_guest_load(d,16,16,{0,0,16,16},false,false,255),"Partial depth/stencil clear discarded the other aspect");
    }
    std::printf("CLEAR_LOAD_GPU_PASS: %u color bytes match load-then-clear, RGBA/BGRA full/scissor/masked; Z16/Z24/Z24F aspect and 1x/2x/4x sample coverage\n",clear_checked);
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
    // Submit two independent recordings in reverse order. Completion of B
    // cannot make A readable, even while an older nonzero result stays held.
    const auto sparse_submissions=queries.stats().auxiliary_submissions;
    auto later_a=make_commands(),later_b=make_commands();
    auto qa=queries.begin(later_a.commands.Get());queries.end(later_a.commands.Get(),qa);
    auto qb=queries.begin(later_b.commands.Get());queries.end(later_b.commands.Get(),qb);
    bool rejected=false;try{(void)queries.read(qa);}catch(const std::logic_error&){rejected=true;}
    require(rejected,"An unsubmitted query became readable");
    readback_check(later_b.commands->Close());ID3D12CommandList* lb[]{later_b.commands.Get()};
    queue->ExecuteCommandLists(1,lb);queries.submitted(queue.Get(),lb,1);queries.wait(qb);
    require(queries.read(qb)==0 && !queries.ready(qa),"Query submission frontier mixed independent lists");
    readback_check(later_a.commands->Close());ID3D12CommandList* la[]{later_a.commands.Get()};
    queue->ExecuteCommandLists(1,la);queries.submitted(queue.Get(),la,1);queries.wait(qa);
    require(queries.read(qa)==0 && queries.read(front)==1024,"A retained query page was recycled prematurely");
    require(queries.stats().auxiliary_submissions==sparse_submissions,"Sparse reports introduced auxiliary queue submissions");
    const auto query_stats=queries.stats();
    require(query_stats.result_maps==query_stats.pages && query_stats.result_maps<32,"Query results remapped per report");
    require(query_stats.retirement_visits<20000,"Query retirement exceeded the page allocation work budget");
    require(!batch_resolves || query_stats.resolve_calls<128,"Dense query resolves were not grouped at submission boundaries");
    std::printf("QUERY_LIFETIME_PASS: maps=%llu pages=%zu retirement_visits=%llu submission_visits=%llu resolves=%llu auxiliary_submissions=%llu mode=%s, reverse submissions and retained visible result, sparse reports add no submissions\n",
        query_stats.result_maps,query_stats.pages,query_stats.retirement_visits,query_stats.submission_visits,query_stats.resolve_calls,query_stats.auxiliary_submissions,batch_resolves?"adaptive":"immediate");
    const auto workspace_reuses=readback_workspace_reuses;
    readback_payload retained_mapping;size_t mapped_checks=0;
    for(unsigned iteration=0;iteration<3;++iteration)
    {
        auto a=texture(DXGI_FORMAT_R8G8B8A8_UNORM,37,19),b=texture(DXGI_FORMAT_B8G8R8A8_UNORM,17,11);
        auto batch=make_commands();
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;heap.NumDescriptors=2;
        ComPtr<ID3D12DescriptorHeap> rtvs;readback_check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&rtvs)));
        auto first=rtvs->GetCPUDescriptorHandleForHeapStart();auto second=first;
        second.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        device->CreateRenderTargetView(a.Get(),nullptr,first);device->CreateRenderTargetView(b.Get(),nullptr,second);
        const float ca[]{float(iteration==0),float(iteration==1),float(iteration==2),1},cb[]{0,1,0,1};
        batch.commands->ClearRenderTargetView(first,ca,0,nullptr);batch.commands->ClearRenderTargetView(second,cb,0,nullptr);
        const transfer_transform transform{37,19,1,transfer_codec::swap32};
        ComPtr<ID3D12Resource> shared_staging;
        const auto staging_desc=CD3DX12_RESOURCE_DESC::Buffer(65536);
        const CD3DX12_HEAP_PROPERTIES staging_heap(D3D12_HEAP_TYPE_READBACK);
        readback_check(device->CreateCommittedResource(&staging_heap,D3D12_HEAP_FLAG_NONE,&staging_desc,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&shared_staging)));
        std::array<readback_request,2> pending{
            record_download_plane(device.Get(),batch.commands.Get(),a.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0,shared_staging.Get(),nullptr,&transform,1024),
            record_download_plane(device.Get(),batch.commands.Get(),b.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0,shared_staging.Get(),nullptr,nullptr,8192)};
        require(pending[0].staging==shared_staging && pending[1].staging==shared_staging,"Disjoint staging heap was not borrowed");
        bool early=false;try{collect_download_plane(pending[0]);}catch(const std::logic_error&){early=true;}
        require(early,"Readback exposed unfinished GPU bytes");
        early=false;try{readback_payload::collect(pending[0]);}catch(const std::logic_error&){early=true;}
        require(early,"Mapped readback exposed unfinished bytes");
        const auto submissions=readback_submissions;
        complete_download_planes(device.Get(),queue.Get(),batch.commands.Get(),pending);
        require(readback_submissions==submissions+1,"Readback batch submitted per plane");
        const auto actual_a=collect_download_plane(pending[0]),actual_b=collect_download_plane(pending[1]);
        require(actual_a.bytes.size()==37*19*4 && actual_b.bytes.size()==17*11*4,"Batched readback dimensions changed");
        surface_readback_batch packets;
        packets.planes.assign(pending.begin(),pending.end());packets.packets={{0,1,false},{1,1,false}};packets.next_offset=16384;
        auto mapped=map_surface_readbacks(packets);
        require(mapped.size()==2 && mapped[0].mapped() && !mapped[1].mapped(),"Dense mapping/pitched fallback not selected");
        require(packets.planes.empty() && packets.next_offset==16384,"Live mapped ranges were recycled");
        require(mapped[0].size()==actual_a.bytes.size() && mapped[1].size()==actual_b.bytes.size(),"Mapped dimensions changed");
        require(!std::memcmp(mapped[0].data(),actual_a.bytes.data(),actual_a.bytes.size()) &&
            !std::memcmp(mapped[1].data(),actual_b.bytes.data(),actual_b.bytes.size()),"Mapped bytes differ from owning collection");
        mapped_checks+=mapped[0].size()+mapped[1].size();
        retained_mapping=std::move(mapped[0]);

        for(size_t i=0;i<actual_a.bytes.size();i+=4)
            require(actual_a.bytes[i]==std::byte{255} && actual_a.bytes[i+1]==std::byte(iteration==2?255:0) && actual_a.bytes[i+2]==std::byte(iteration==1?255:0) && actual_a.bytes[i+3]==std::byte(iteration==0?255:0),"Batched transformed plane changed");
        for(size_t i=0;i<actual_b.bytes.size();i+=4)
            require(actual_b.bytes[i]==std::byte{0} && actual_b.bytes[i+1]==std::byte{255} && actual_b.bytes[i+2]==std::byte{0} && actual_b.bytes[i+3]==std::byte{255},"Batched native plane changed");
    }
    require(retained_mapping.mapped() && retained_mapping.size()==37*19*4 && retained_mapping[0]==std::byte{255},"Mapping lost resource after packet destruction");
    std::printf("MAPPED_READBACK_GPU_PASS byte_comparisons=%zu early_read_rejected=1 pitched_fallback=1 offsets_retained=1 move_lifetime=1\n",mapped_checks);
    require(readback_workspace_reuses>=workspace_reuses+4,"Completed compute workspace was not reused");
    UINT64 cached_workspace_bytes=0;for(const auto& work:readback_workspace_pool)cached_workspace_bytes+=readback_workspace_bytes(*work);
    require(cached_workspace_bytes<=readback_workspace_budget,"Readback workspace cache exceeded budget");
    std::puts("READBACK_BATCH_PASS: disjoint shared staging offsets; changing transformed pixels; fenced compute reuse; one submission per pair; early-read rejection; three fence generations");
    pipeline_semantics_gpu_check(device.Get(),queue.Get());
    unsigned errors=0;
    for(UINT64 i=0;i<validation->GetNumStoredMessages();++i){SIZE_T size=0;validation->GetMessage(i,nullptr,&size);std::vector<char> data(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(data.data());validation->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR){++errors;std::fprintf(stderr,"SDK: %s\n",m->pDescription);}}
    require(errors==0,"D3D12 debug layer rejected blit/query commands");
    std::printf("BLIT_QUERY_GPU_PASS: %u RGB/alpha comparisons, RGBA/BGRA/RGB565, nearest/linear/clip/self-copy, 1208 queries, depth-visible=1024 depth-occluded=0, prefix/tail fences, SDK errors=%u\n",checked,errors);
    return 0;
 }
 catch(const std::exception& e){std::fprintf(stderr,"BLIT_QUERY_GPU_FAIL: %s\n",e.what());return 1;}
}
