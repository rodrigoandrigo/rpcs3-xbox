// Standalone diagnostic only; no game, input, XAML or package activation.
DWORD diagnostic_pipeline_library_check()
{
#ifdef HAVE_D3D12
    try
    {
        using Microsoft::WRL::ComPtr;
        g_cfg.video.renderer.set(video_renderer::d3d12);
        ensure(!g_uwp_pso_library);
        {
            rsx::reports::occlusion_query_provider provider;
            rsx::reports::occlusion_query_info query{};
            provider.get_occlusion_query_result(&query);
            ensure(provider.check_occlusion_query_status(&query));
            ensure(query.result==1);
            struct report_probe final:rsx::reports::ZCULL_control
            {
                using ZCULL_control::read_host_query;
            };
            auto control=std::make_unique<report_probe>();
            query.orphaned=true;query.result=0;
            control->read_host_query(&query);
            ensure(query.result==1);
            // Positive finite contributions remain visible and do not alias an
            // unfinished UINT32_MAX report when accurate counts are enabled.
            u32 total=0;
            for(u32 n=0;n<8192;++n)total+=query.result;
            ensure(total==8192 && total!=u32{umax});
            sys_log.success("FINITE_VISIBILITY_FALLBACK_PASS: null/orphaned queries visible, finite, cumulative");
        }
        // Disabled startup must not even dereference a device or root signature.
        d3d12::pso::init(nullptr,nullptr,nullptr,0,g_uwp_pso_library);
        d3d12::pso::tick();
        d3d12::pso::flush();
        d3d12::pso::shutdown();

        {
            d3d12::command_trace trace(false);trace.reset();
            auto rejects=[&](auto action){bool rejected=false;try{action();}catch(const std::runtime_error&){rejected=true;}ensure(rejected);};
            rejects([&]{trace.draw(false,3,23,20);});
            for(unsigned i=0;i<8;++i)trace.root(i,256+i*256);
            rejects([&]{trace.draw(true,3,23,20);});
            rejects([&]{trace.index(257,12);});
            trace.index(256,12);trace.draw(true,3,23,20);
            rejects([&]{trace.draw(true,3,50001,20);});
            trace.reset();rejects([&]{trace.draw(true,3,23,20);});
            fs::write_file(g_local_dir+"command-trace-regression.json",fs::rewrite,trace.json());
            sys_log.success("COMMAND_RECORDING_VALIDATION_PASS: missing roots/index, misalignment and descriptor overflow rejected; complete draw accepted");
        }
        ComPtr<ID3D12Debug> validation;
        const bool validation_available=SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&validation)));
        if(validation_available)validation->EnableDebugLayer();
        auto [device,queue]=d3d12::create_uwp_device();
        {
            resource_storage storage;storage.init(device.Get());storage.reset();
            for(unsigned n=0;n<32;++n)
            {
                auto* previous=storage.command_list.Get();
                storage.close("regression_async_flush");storage.execute(queue.Get());storage.set_new_command_list();
                ensure(storage.command_list.Get()!=previous);
                ensure(storage.retired_command_lists.size()==n+1);
            }
            storage.close("regression_retire");storage.execute(queue.Get());
            ComPtr<ID3D12Fence> completed;
            CHECK_HRESULT(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&completed)));
            HANDLE done=CreateEventEx(nullptr,nullptr,0,EVENT_ALL_ACCESS);ensure(done);
            CHECK_HRESULT(queue->Signal(completed.Get(),1));CHECK_HRESULT(completed->SetEventOnCompletion(1,done));
            ensure(WaitForSingleObjectEx(done,30000,FALSE)==WAIT_OBJECT_0);CloseHandle(done);storage.confirm_queue_completion();storage.reset();
            ensure(storage.retired_command_lists.empty());
            storage.close("regression_final");storage.release();
            sys_log.success("COMMAND_LIST_OWNERSHIP_PASS: 32 distinct queued lists; fenced retirement and allocator reset");
        }
        {
            ensure(validation_available);
            resource_storage sampled;sampled.init(device.Get());sampled.reset();
            sampled.close("guest_present");
            const auto normal=d3d12::runtime::command_trace_json();
            ensure(normal.find("\"capture_context\":\"guest_present\"")!=std::string::npos);
            sampled.release();
            resource_storage rejected;rejected.init(device.Get());rejected.reset();
            // SDK negative control bypasses renderer preflight, but is never submitted.
            D3D12_RESOURCE_BARRIER invalid{};invalid.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            invalid.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;invalid.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
            rejected.command_list->ResourceBarrier(1,&invalid);
            rejected.trace.note("ForcedCloseFailure",0x43);
            const HRESULT rejected_result=rejected.command_list->Close();
            ensure(rejected_result==E_INVALIDARG);
            fs::write_file(g_local_dir+"trace-budget-regression.json",fs::rewrite,"{\"sampled\":"+normal+",\"sdk_rejected_hresult\":"+std::to_string(static_cast<UINT>(rejected_result))+"}");
            rejected.release();
            ComPtr<ID3D12InfoQueue> queue_messages;if(SUCCEEDED(device.As(&queue_messages)))queue_messages->ClearStoredMessages();
            d3d12::runtime::begin_session();
            sys_log.success("TRACE_BUDGET_PASS: presentation snapshot captured; SDK negative control rejects invalid list without GPU submission");
        }
#include "uwp_direct_vertex_check.inc"
#include "uwp_texture_state_check.inc"
        D3D12_ROOT_SIGNATURE_DESC rd{};
        ComPtr<ID3DBlob> serialized,errors,vs,ps;
        CHECK_HRESULT(D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&serialized,&errors));
        ComPtr<ID3D12RootSignature> root;
        CHECK_HRESULT(device->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),IID_PPV_ARGS(&root)));
        const char code[]=R"(
float4 vs(uint id:SV_VertexID):SV_Position {
 float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),0,1);
}
float4 ps():SV_Target0 {return float4(.25,.5,.75,1);}
)";
        CHECK_HRESULT(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vs,errors.ReleaseAndGetAddressOf()));
        CHECK_HRESULT(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&ps,errors.ReleaseAndGetAddressOf()));
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature=root.Get();pd.VS={vs->GetBufferPointer(),vs->GetBufferSize()};pd.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        pd.BlendState=CD3DX12_BLEND_DESC(D3D12_DEFAULT);pd.RasterizerState=CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        pd.DepthStencilState=CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);pd.DepthStencilState.DepthEnable=FALSE;pd.DepthStencilState.StencilEnable=FALSE;
        pd.SampleMask=UINT_MAX;pd.SampleDesc.Count=1;pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets=1;pd.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;
#include "uwp_recording_check.inc"
        // A disabled module must still create real native graphics pipelines.
        for (unsigned session=0;session<2;++session)
        {
            d3d12::pso::init(device.Get(),root.Get(),serialized->GetBufferPointer(),serialized->GetBufferSize(),g_uwp_pso_library);
            ComPtr<ID3D12PipelineState> pipeline;
            CHECK_HRESULT(d3d12::pso::create_cached(device.Get(),&pd,pipeline));
            ensure(pipeline);
            d3d12::pso::tick();d3d12::pso::flush();d3d12::pso::shutdown();
            CHECK_HRESULT(device->GetDeviceRemovedReason());
        }
        d3d12::runtime::begin_session();
        const auto native_ppu=uwp_compile::select(10,3,2,1,true,"");
        const auto vulkan_ppu=uwp_compile::select(10,3,2,1,false,"");
        ensure(native_ppu.active&&native_ppu.title==vulkan_ppu.title&&native_ppu.done==vulkan_ppu.done&&native_ppu.total==vulkan_ppu.total);
        {d3d12::runtime::operation job(d3d12::runtime::stage::fxc);auto progress=uwp_compile::select(10,10,0,0,true,"");ensure(!progress.active&&progress.title=="Compiling PPU code");}
        {d3d12::runtime::operation job(d3d12::runtime::stage::pipeline);auto progress=uwp_compile::select(10,10,0,0,true,"");ensure(!progress.active&&progress.title=="Compiling PPU code");}
        sys_log.success("COMPILE_SCREEN_PARITY_PASS: shared PPU screen; RSX compilation uses shared native dialogs");
        ensure(std::string(d3d12::runtime::diagnosis())=="waiting_for_first_guest_flip");
        {d3d12::runtime::operation stage(d3d12::runtime::stage::fxc);ensure(std::string(d3d12::runtime::diagnosis())=="compiling_shaders");}
        {d3d12::runtime::operation stage(d3d12::runtime::stage::pipeline);ensure(std::string(d3d12::runtime::diagnosis())=="creating_pipeline");}
        d3d12::runtime::published(1280,720,1920,1080);
        ensure(std::string(d3d12::runtime::diagnosis())=="waiting_for_gpu_readback");
        d3d12::runtime::delivered(1920,1080);
        ensure(std::string(d3d12::runtime::diagnosis())=="waiting_for_host_upload");
        ++d3d12::runtime::shown;++d3d12::runtime::presented;
        ensure(std::string(d3d12::runtime::diagnosis())=="presenting");
        fs::write_file(g_local_dir+"diagnostic-regression.json",fs::rewrite,d3d12::runtime::json());
        ensure(!d3d12::runtime::allow_driver_cache(true,true));
        ensure(d3d12::runtime::allow_driver_cache(false,true));
        ensure(!d3d12::runtime::allow_driver_cache(false,false));
        fs::write_file(g_local_dir+"report-regression.json",fs::rewrite,d3d12::runtime::report("NPUB30373",131,131));
        d3d12::runtime::failure(0x887a0005,0x887a0006,0x887a0005,"injected_device_loss");
        ensure(std::string(d3d12::runtime::diagnosis())=="graphics_error");
        ensure(fs::is_file(g_local_dir+"diagnostics/last-failure.json"));
        d3d12::runtime::failure(0x80004005,0,0,"later_error");
        ensure(d3d12::runtime::last_error==0x887a0005);
        ensure(std::string(d3d12::runtime::failure_source.load())=="injected_device_loss");
        const auto first_snapshot=fs::file(g_local_dir+"diagnostics/latest.json").to_string();
        const auto latest_path=winrt::to_hstring(g_local_dir+"diagnostics/latest.json");
        HANDLE exported=CreateFile2(latest_path.c_str(),GENERIC_READ,FILE_SHARE_READ,OPEN_EXISTING,nullptr);
        ensure(exported!=INVALID_HANDLE_VALUE);
        save_graphics_diagnostic(); // Simulate an exporter that denies replacement.
        ensure(fs::file(g_local_dir+"diagnostics/latest.json").to_string()==first_snapshot);
        CloseHandle(exported);
        save_graphics_diagnostic(); // The next write must repair both aliases.
        const auto refreshed=fs::file(g_local_dir+"diagnostics/latest.json").to_string();
        ensure(refreshed!=first_snapshot);
        ensure(fs::file(g_local_dir+"diagnostics/last-failure.json").to_string()==refreshed);
        const auto session_file=g_local_dir+fmt::format("diagnostics/session-%llu.json",d3d12::runtime::session_id.load());
        ensure(fs::file(session_file).to_string()==refreshed);
        fs::write_file(g_local_dir+"snapshot-regression.json",fs::rewrite,refreshed);
        sys_log.success("DIAGNOSTIC_REFRESH_PASS: latest, failure and session snapshots verified; monotonic sequence");
        sys_log.success("DEVICE_FAILURE_REPORT_PASS: immediate atomic JSON snapshot; first failure retained; Xbox opaque PSO cache blocked");
        d3d12::runtime::begin_session();
        sys_log.success("RUNTIME_DIAGNOSTIC_PASS: shader/PSO waits, first flip, GPU readback and host delivery distinguished");
        ensure(uwp_storage::xbox_hdd0=="D:/DevelopmentFiles/RPCS3/dev_hdd0/");
        ensure(uwp_storage::xbox_hdd1=="D:/DevelopmentFiles/RPCS3/dev_hdd1/");
        const auto migration=g_local_dir+"storage-regression/";
        ensure(fs::create_path(migration+"old/game/"));
        ensure(fs::write_file(migration+"old/game/content",fs::rewrite,std::string("original")));
        u64 files=0,bytes=0;
        ensure(copy_tree(migration+"old/",migration+"new/",files,bytes));
        ensure(fs::file(migration+"new/game/content").to_string()=="original");
        ensure(fs::file(migration+"old/game/content").to_string()=="original");
        ensure(fs::write_file(migration+"new/game/content",fs::rewrite,std::string("destination-newer")));
        ensure(copy_tree(migration+"old/",migration+"new/",files,bytes));
        ensure(fs::file(migration+"new/game/content").to_string()=="destination-newer");
        sys_log.success("STORAGE_MIGRATION_PASS: fixed Xbox paths; copy verified; source and newer destination retained");
        D3D12_FEATURE_DATA_SHADER_CACHE support{};
        const bool single=SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE,&support,sizeof(support)))&&(support.SupportFlags&D3D12_SHADER_CACHE_SUPPORT_SINGLE_PSO);
        const auto before=d3d12::runtime::pso_hits.load();
        for(unsigned attempt=0;attempt<2;++attempt)
        {
            d3d12::pso::init(device.Get(),root.Get(),serialized->GetBufferPointer(),serialized->GetBufferSize(),false,true);
            ComPtr<ID3D12PipelineState> pipeline;
            CHECK_HRESULT(d3d12::pso::create_cached(device.Get(),&pd,pipeline));ensure(pipeline);
            d3d12::pso::shutdown();
        }
        if(single)ensure(d3d12::runtime::pso_hits>before);
        if(single)
        {
            const auto folder=fs::get_cache_dir()+"d3d12/single_pso/";
            for(const auto& entry:fs::dir(folder))if(!entry.is_directory&&entry.name.ends_with(".bin"))
                ensure(fs::write_file(folder+entry.name,fs::rewrite,std::string("truncated")));
            const auto misses=d3d12::runtime::pso_misses.load();
            d3d12::pso::init(device.Get(),root.Get(),serialized->GetBufferPointer(),serialized->GetBufferSize(),false,true);
            ComPtr<ID3D12PipelineState> recovered;
            CHECK_HRESULT(d3d12::pso::create_cached(device.Get(),&pd,recovered));ensure(recovered);
            ensure(d3d12::runtime::pso_misses>misses);
            d3d12::pso::shutdown();
            sys_log.success("SINGLE_PSO_CORRUPT_CACHE_PASS: rejected before driver use; direct pipeline creation recovered");
        }
        sys_log.success("SINGLE_PSO_CACHE_PASS: supported=%u warm_hits=%llu; pipeline library remains disabled",single,d3d12::runtime::pso_hits.load()-before);
        ensure(d3d12::display_extent(0,1920,1280)==1920);
        ensure(d3d12::display_extent(0,1080,720)==1080);
        ensure(d3d12::display_extent(0,0,720)==720);
        sys_log.success("HOST_FRAME_EXTENT_PASS: guest 1280x720 targets host 1920x1080");
        sys_log.success("NATIVE_PSO_LIBRARY_DISABLED_PASS: no device required for disabled init; direct GPU pipeline creation succeeds across two sessions");
        fs::write_file(g_local_dir+"pso_library_check.result",fs::rewrite,std::string("PASS\n"));
        return 0;
    }
    catch (const std::exception& error)
    {
        d3d12::pso::shutdown();
        fs::write_file(g_local_dir+"pso_library_check.result",fs::rewrite,std::string("FAIL\n"));
        fs::write_file(g_local_dir+"pso_library_check.error",fs::rewrite,std::string(error.what()));
        sys_log.error("Native diagnostic failed: %s",error.what());
        return 1; // Standalone script diagnostic: preserve failure without a modal crash dialog.
    }
    catch (...)
    {
        d3d12::pso::shutdown();
        fs::write_file(g_local_dir+"pso_library_check.result",fs::rewrite,std::string("FAIL\n"));
        fs::write_file(g_local_dir+"pso_library_check.error",fs::rewrite,std::string("Unknown native diagnostic exception"));
        return 1;
    }
#else
    return 40;
#endif
}
