            {
                const auto heap=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
                const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,8,8,1,1);
                ComPtr<ID3D12Resource> image;ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
                CHECK_HRESULT(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&image)));
                CHECK_HRESULT(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
                CHECK_HRESULT(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
                D3D12_RESOURCE_BARRIER b=CD3DX12_RESOURCE_BARRIER::Transition(image.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COPY_SOURCE);
                d3d12::barriers::record(commands.Get(),1,&b);
                unsigned rejected=0;std::vector<std::string> negative_reports;
                auto rejects=[&](auto action){
                    ComPtr<ID3D12CommandAllocator> bad_allocator;ComPtr<ID3D12GraphicsCommandList> bad;
                    CHECK_HRESULT(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&bad_allocator)));
                    CHECK_HRESULT(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,bad_allocator.Get(),nullptr,IID_PPV_ARGS(&bad)));
                    d3d12::barriers::reset(bad.Get());bool caught=false;
                    try{action(bad.Get());}catch(const std::runtime_error&){caught=true;++rejected;}
                    ensure(caught&&!d3d12::barriers::valid_to_submit(bad.Get()));
                    negative_reports.push_back(d3d12::barriers::json(bad.Get()));
                    CHECK_HRESULT(bad->Close()); // Rejected list is discarded and never submitted.
                };
                for(auto state:{D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_DEPTH_WRITE,
                    D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_COPY_DEST|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                    D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_COPY_DEST|D3D12_RESOURCE_STATE_RENDER_TARGET)})
                {b.Transition.StateAfter=state;rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});}
                b.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;b.Transition.Subresource=2;
                rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});
                b.Transition.Subresource=0;b.Flags=D3D12_RESOURCE_BARRIER_FLAGS(3);
                rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});b.Flags=D3D12_RESOURCE_BARRIER_FLAG_NONE;
                ComPtr<ID3D12Resource> upload,readback;const auto buffer=CD3DX12_RESOURCE_DESC::Buffer(256);
                const auto host=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD),read=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
                CHECK_HRESULT(device->CreateCommittedResource(&host,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)));
                CHECK_HRESULT(device->CreateCommittedResource(&read,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)));
                b=CD3DX12_RESOURCE_BARRIER::Transition(upload.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,D3D12_RESOURCE_STATE_COPY_SOURCE);
                d3d12::barriers::record(commands.Get(),1,&b); // read subset remains immutable GENERIC_READ; no illegal barrier emitted
                b.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_DEST;rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});
                b=CD3DX12_RESOURCE_BARRIER::Transition(readback.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COPY_SOURCE);
                rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});
                b=CD3DX12_RESOURCE_BARRIER::Transition(nullptr,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COPY_SOURCE);
                rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});
                b={};b.Type=static_cast<D3D12_RESOURCE_BARRIER_TYPE>(9);rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});
                b={};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;b.Flags=D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY;rejects([&](auto* bad){d3d12::barriers::record(bad,1,&b);});
                D3D12_RESOURCE_BARRIER alias{};alias.Type=D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
                d3d12::barriers::record(commands.Get(),1,&alias);
                const auto tracked=d3d12::barriers::get(commands.Get());ensure(tracked->resources.at(image.Get()).states[0]==d3d12::barriers::unknown);
                ensure(d3d12::barriers::valid_to_submit(commands.Get()));
                CHECK_HRESULT(commands->Close());ID3D12CommandList* lists[]{commands.Get()};queue->ExecuteCommandLists(1,lists);
                ComPtr<ID3D12Fence> fence;CHECK_HRESULT(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
                HANDLE event=CreateEventEx(nullptr,nullptr,0,EVENT_ALL_ACCESS);ensure(event);CHECK_HRESULT(queue->Signal(fence.Get(),1));CHECK_HRESULT(fence->SetEventOnCompletion(1,event));
                ensure(WaitForSingleObjectEx(event,30000,FALSE)==WAIT_OBJECT_0);CloseHandle(event);
                ensure(rejected==12);
                std::ostringstream report;report<<"{\"rejected\":"<<rejected<<",\"validation_error\":\"expected_negative_controls_only\",\"negative_cases\":[";
                for(usz i=0;i<negative_reports.size();++i){if(i)report<<',';report<<negative_reports[i];}
                report<<"],\"positive\":"<<d3d12::barriers::json(commands.Get())<<'}';
                fs::write_file(g_local_dir+"resource-preflight-regression.json",fs::rewrite,report.str());
                sys_log.success("RESOURCE_STATE_PREFLIGHT_PASS: %u invalid state/flag/subresource/heap cases rejected before recording; upload read subset and null alias validated by GPU",rejected);
            }
