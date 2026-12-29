// Actual native recorder, exercised without firmware, game or package activation.
DWORD diagnostic_surface_batch_check()
{
    try
    {
        using namespace d3d12;
        const auto check=[](bool ok) { if(!ok) throw std::runtime_error("Surface batch invariant failed"); };
        ComPtr<ID3D12Debug> debug;
        readback_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))); debug->EnableDebugLayer();
        ComPtr<ID3D12Device> device;
        readback_check(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)));
        g_d3d12_device=device.Get();
        ComPtr<ID3D12InfoQueue> validation; readback_check(device.As(&validation));
        D3D12_COMMAND_QUEUE_DESC q{}; ComPtr<ID3D12CommandQueue> queue;
        readback_check(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)));
        resource_storage storage; storage.init(device.Get()); storage.set_new_command_list();
        d3d12_data_heap staging; staging.init(device.Get(),1024*1024,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        sample_pipeline_cache cache;
        std::vector<ComPtr<ID3D12Resource>> images;
        std::vector<surface_readback_spec> specs;
        ComPtr<ID3D12DescriptorHeap> rtvs,dsvs;
        const D3D12_DESCRIPTOR_HEAP_DESC rh{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2},dh{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,2};
        readback_check(device->CreateDescriptorHeap(&rh,IID_PPV_ARGS(&rtvs)));
        readback_check(device->CreateDescriptorHeap(&dh,IID_PPV_ARGS(&dsvs)));
        for(unsigned i=0;i<4;++i)
        {
            const bool depth=i>=2;
            const auto fmt=i==0?DXGI_FORMAT_B8G8R8A8_UNORM:i==1?DXGI_FORMAT_R8G8B8A8_UNORM:
                i==2?DXGI_FORMAT_R24G8_TYPELESS:DXGI_FORMAT_R32G8X24_TYPELESS;
            auto desc=CD3DX12_RESOURCE_DESC::Tex2D(fmt,37-i*4,19-i*2,1,1,1,0,
                depth?D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL:D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            const auto state=depth?D3D12_RESOURCE_STATE_DEPTH_WRITE:D3D12_RESOURCE_STATE_RENDER_TARGET;
            const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
            ComPtr<ID3D12Resource> image;
            readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&image)));
            if(depth)
            {
                D3D12_DEPTH_STENCIL_VIEW_DESC view{};view.Format=i==2?DXGI_FORMAT_D24_UNORM_S8_UINT:DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
                view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
                const CD3DX12_CPU_DESCRIPTOR_HANDLE handle(dsvs->GetCPUDescriptorHandleForHeapStart(),i-2,device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV));
                device->CreateDepthStencilView(image.Get(),&view,handle);
            }
            else
            {
                const CD3DX12_CPU_DESCRIPTOR_HANDLE handle(rtvs->GetCPUDescriptorHandleForHeapStart(),i,device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV));
                device->CreateRenderTargetView(image.Get(),nullptr,handle);
            }
            specs.push_back({image.Get(),state,i==0?rsx::surface_color_format::a8r8g8b8:rsx::surface_color_format::a8b8g8r8,
                i==3?rsx::surface_depth_format2::z24s8_float:rsx::surface_depth_format2::z24s8_uint,sample_pattern::center,depth});
            images.push_back(std::move(image));
        }
        auto crop=specs[0];crop.rectangle=D3D12_BOX{3,2,0,21,13,1};specs.push_back(crop);
        auto stencil=specs[2];stencil.stencil_only=true;specs.push_back(stencil);
        auto depth_only=specs[3];depth_only.include_stencil=false;specs.push_back(depth_only);
        unsigned compared=0;
        for(unsigned iteration=0;iteration<3;++iteration)
        {
            const float color[]{iteration==0?1.f:0.f,iteration==1?1.f:0.f,iteration==2?1.f:0.f,1.f};
            for(unsigned i=0;i<2;++i)
            {
                const CD3DX12_CPU_DESCRIPTOR_HANDLE handle(rtvs->GetCPUDescriptorHandleForHeapStart(),i,device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV));
                storage.command_list->ClearRenderTargetView(handle,color,0,nullptr);
                const CD3DX12_CPU_DESCRIPTOR_HANDLE z(dsvs->GetCPUDescriptorHandleForHeapStart(),i,device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV));
                storage.command_list->ClearDepthStencilView(z,D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,0.25f*(iteration+1),UINT8(0x51+iteration),0,nullptr);
            }
            storage.pending_gpu_work=true;
            std::vector<std::vector<std::byte>> reference;
            for(const auto& spec:specs)
            {
                if(spec.rectangle)
                    reference.push_back(rsx::download_blit_rectangle(spec.image,spec.color,device.Get(),queue.Get(),staging,storage,spec.state,*spec.rectangle));
                else if(spec.stencil_only)
                    reference.push_back(rsx::download_stencil_surface(spec.image,device.Get(),queue.Get(),staging,storage,spec.state,spec.pattern,&cache));
                else if(!spec.include_stencil)
                    reference.push_back(rsx::download_depth_surface(spec.image,spec.depth,device.Get(),queue.Get(),staging,storage,spec.state,spec.pattern,&cache,false)[0]);
                else
                    reference.push_back(common_surface_traits::pack_bound_guest_grid(storage,device.Get(),queue.Get(),staging,
                        spec.image,spec.state,spec.pattern,&cache,spec.color,spec.depth,spec.is_depth));
            }
            auto batch=std::make_shared<surface_readback_batch>();storage.temporary_passes.push_back(batch);
            for(const auto& spec:specs)record_surface_readback(*batch,spec,device.Get(),queue.Get(),storage,staging.get_heap(),&cache);
            bool rejected=false;try{(void)collect_surface_readbacks(*batch);}catch(const std::logic_error&){rejected=true;}
            check(rejected);
            const auto submissions=readback_submissions;
            complete_download_planes(device.Get(),queue.Get(),storage.command_list.Get(),batch->planes,
                [&](auto*){storage.execute(queue.Get());});
            storage.set_new_command_list(true);
            check(readback_submissions==submissions+1);
            const auto actual=collect_surface_readbacks(*batch);check(actual==reference);
            for(const auto& bytes:actual)compared+=unsigned(bytes.size());
            storage.temporary_passes.clear();
        }
        unsigned errors=0;
        for(UINT64 i=0;i<validation->GetNumStoredMessages();++i)
        {
            SIZE_T size=0;validation->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
            auto* m=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());validation->GetMessage(i,m,&size);
            if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)++errors;
        }
        check(!errors);storage.release();
        fs::write_file(g_local_dir+"surface-batch-result.txt",fs::rewrite,
            fmt::format("SURFACE_BATCH_PASS bytes=%u groups=3 surfaces=21 planes=27 SDK_errors=%u; native recorder; legacy byte equivalence; changing pixels; early-read rejection\n",compared,errors));
        return 0;
    }
    catch(const std::exception& error)
    {
        fs::write_file(g_local_dir+"surface-batch-result.txt",fs::rewrite,std::string("SURFACE_BATCH_FAIL: ")+error.what()+"\n");
        return 1;
    }
}
