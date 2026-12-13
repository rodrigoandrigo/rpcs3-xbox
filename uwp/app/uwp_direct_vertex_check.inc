        {
            CD3DX12_DESCRIPTOR_RANGE range;range.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0);
            CD3DX12_ROOT_PARAMETER parameter;parameter.InitAsDescriptorTable(1,&range);
            D3D12_ROOT_SIGNATURE_DESC rd{1,&parameter};ComPtr<ID3DBlob> blob,errors,vs,ps;ComPtr<ID3D12RootSignature> root;
            CHECK_HRESULT(D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors));
            CHECK_HRESULT(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
            const char source[]=R"(ByteAddressBuffer source:register(t0);struct V{float4 p:SV_Position;float4 c:COLOR0;};
V vs(uint id:SV_VertexID){float4 d=asfloat(source.Load4(id*16));V v;v.p=float4(d.xy,0,1);v.c=float4(d.zw,0,1);return v;}
float4 ps(V v):SV_Target0{return v.c;})";
            CHECK_HRESULT(D3DCompile(source,sizeof(source)-1,nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vs,&errors));
            CHECK_HRESULT(D3DCompile(source,sizeof(source)-1,nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&ps,&errors));
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.VS={vs->GetBufferPointer(),vs->GetBufferSize()};pd.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
            pd.BlendState=CD3DX12_BLEND_DESC(D3D12_DEFAULT);pd.RasterizerState=CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);pd.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
            pd.DepthStencilState=CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);pd.DepthStencilState.DepthEnable=FALSE;pd.DepthStencilState.StencilEnable=FALSE;
            pd.SampleMask=UINT_MAX;pd.SampleDesc.Count=1;pd.NumRenderTargets=1;pd.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            ComPtr<ID3D12PipelineState> pipeline;CHECK_HRESULT(device->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&pipeline)));
            const auto host=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD),gpu=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
            const auto buffer=CD3DX12_RESOURCE_DESC::Buffer(768),target=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,8,4,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            ComPtr<ID3D12Resource> upload,output;CHECK_HRESULT(device->CreateCommittedResource(&host,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)));
            CHECK_HRESULT(device->CreateCommittedResource(&gpu,D3D12_HEAP_FLAG_NONE,&target,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&output)));
            void* bytes=nullptr;CHECK_HRESULT(upload->Map(0,nullptr,&bytes));std::memset(bytes,0,768);
            const float left[]{-1,1,1,0,3,1,1,0,-1,-3,1,0},right[]{-1,1,0,1,3,1,0,1,-1,-3,0,1};
            std::memcpy(static_cast<char*>(bytes)+256,left,sizeof(left));std::memcpy(static_cast<char*>(bytes)+512,right,sizeof(right));upload->Unmap(0,nullptr);
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,2,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};ComPtr<ID3D12DescriptorHeap> descriptors,rtvs;
            CHECK_HRESULT(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&descriptors)));hd={D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1,D3D12_DESCRIPTOR_HEAP_FLAG_NONE};CHECK_HRESULT(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtvs)));
            const UINT stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            for(UINT i=0;i<2;++i){D3D12_SHADER_RESOURCE_VIEW_DESC view{};view.Format=DXGI_FORMAT_R32_TYPELESS;view.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;view.Buffer.Flags=D3D12_BUFFER_SRV_FLAG_RAW;view.Buffer.NumElements=12;view.Buffer.FirstElement=(256+i*256)/4;
                device->CreateShaderResourceView(upload.Get(),&view,CD3DX12_CPU_DESCRIPTOR_HANDLE(descriptors->GetCPUDescriptorHandleForHeapStart(),i,stride));}
            device->CreateRenderTargetView(output.Get(),nullptr,rtvs->GetCPUDescriptorHandleForHeapStart());
            ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;CHECK_HRESULT(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
            CHECK_HRESULT(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),pipeline.Get(),IID_PPV_ARGS(&commands)));
            const auto rtv=rtvs->GetCPUDescriptorHandleForHeapStart();commands->OMSetRenderTargets(1,&rtv,FALSE,nullptr);const float black[]{0,0,0,1};commands->ClearRenderTargetView(rtv,black,0,nullptr);
            ID3D12DescriptorHeap* heaps[]{descriptors.Get()};commands->SetDescriptorHeaps(1,heaps);commands->SetGraphicsRootSignature(root.Get());commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const D3D12_RECT scissor{0,0,8,4};commands->RSSetScissorRects(1,&scissor);
            for(UINT i=0;i<2;++i){D3D12_VIEWPORT viewport{float(i*4),0,4,4,0,1};commands->RSSetViewports(1,&viewport);commands->SetGraphicsRootDescriptorTable(0,CD3DX12_GPU_DESCRIPTOR_HANDLE(descriptors->GetGPUDescriptorHandleForHeapStart(),i,stride));commands->DrawInstanced(3,1,0,0);}
            const auto pixels=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),output.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0);
            for(UINT y=0;y<4;++y)for(UINT x=0;x<8;++x){const auto offset=(y*8+x)*4;ensure(std::to_integer<UINT>(pixels.bytes[offset])==(x<4?255:0)&&std::to_integer<UINT>(pixels.bytes[offset+1])==(x<4?0:255));}
            {
                d3d12::feedback_cache feedback;ComPtr<ID3D12Resource> previous;
                for(UINT iteration=0;iteration<2;++iteration)
                {
                    CHECK_HRESULT(allocator->Reset());CHECK_HRESULT(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
                    if(iteration)
                    {
                        feedback.invalidate_all();ensure(!feedback.find(output.Get())&&feedback.recycle(output.Get())==previous.Get());
                        const float blue[]{0,0,1,1};commands->ClearRenderTargetView(rtv,blue,0,nullptr);
                    }
                    auto desc=target;desc.Flags=D3D12_RESOURCE_FLAG_NONE;ComPtr<ID3D12Resource> snapshot=feedback.recycle(output.Get());
                    if(snapshot){ensure(snapshot.Get()==previous.Get());D3D12_RESOURCE_BARRIER reuse=CD3DX12_RESOURCE_BARRIER::Transition(snapshot.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,D3D12_RESOURCE_STATE_COPY_DEST);d3d12::barriers::record(commands.Get(),1,&reuse);}
                    else CHECK_HRESULT(device->CreateCommittedResource(&gpu,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&snapshot)));
                    D3D12_RESOURCE_BARRIER b=CD3DX12_RESOURCE_BARRIER::Transition(output.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);d3d12::barriers::record(commands.Get(),1,&b);
                    commands->CopyResource(snapshot.Get(),output.Get());b.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_SOURCE;b.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;d3d12::barriers::record(commands.Get(),1,&b);
                    b=CD3DX12_RESOURCE_BARRIER::Transition(snapshot.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_GENERIC_READ);d3d12::barriers::record(commands.Get(),1,&b);
                    feedback.store(output.Get(),snapshot.Get());ensure(feedback.find(output.Get())==snapshot.Get());
                    const auto image=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),feedback.find(output.Get()),D3D12_RESOURCE_STATE_GENERIC_READ,0);
                    if(iteration){ensure(snapshot.Get()==previous.Get());for(UINT pixel=0;pixel<32;++pixel)ensure(image.bytes[pixel*4]==std::byte{0}&&image.bytes[pixel*4+1]==std::byte{0}&&image.bytes[pixel*4+2]==std::byte{255});}
                    else ensure(image.bytes==pixels.bytes);
                    previous=snapshot;
                }
                feedback.clear();ensure(!feedback.find(output.Get()));
                ensure(!d3d12::depth_may_write(false,true,false)&&!d3d12::depth_may_write(true,false,false)&&d3d12::depth_may_write(true,true,false)&&d3d12::depth_may_write(false,false,true));
                sys_log.success("FEEDBACK_SNAPSHOT_CACHE_PASS: unchanged source reuses image; source write invalidates contents and recycles the same image with barriers; exact red/green then blue GPU pixels; depth write predicate checked");
            }
            const auto allocation=d3d12::resource_allocation_bytes(device.Get(),output.Get());
            UINT64 cached=0;UINT size=sizeof(cached);CHECK_HRESULT(output->GetPrivateData(d3d12::allocation_size_tag,&size,&cached));ensure(cached==allocation);
            d3d12::gpu_references references;for(UINT i=0;i<16;++i){references.hold(device.Get(),output.Get());ensure(references.bytes()==allocation);references.clear_completed();}
            D3D12_DESCRIPTOR_HEAP_DESC sh{D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,2048,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};ComPtr<ID3D12DescriptorHeap> samplers,next;
            CHECK_HRESULT(device->CreateDescriptorHeap(&sh,IID_PPV_ARGS(&samplers)));CHECK_HRESULT(device->CreateDescriptorHeap(&sh,IID_PPV_ARGS(&next)));
            ensure(d3d12::select_sampler_bank(samplers.Get(),0).copy);d3d12::commit_sampler_bank(samplers.Get(),0);
            auto selection=d3d12::select_sampler_bank(samplers.Get(),20);ensure(!selection.copy&&selection.offset==0);
            ++d3d12::sampler_epoch();ensure(d3d12::select_sampler_bank(samplers.Get(),20).copy);d3d12::commit_sampler_bank(samplers.Get(),20);
            selection=d3d12::select_sampler_bank(samplers.Get(),40);ensure(!selection.copy&&selection.offset==20);
            ensure(d3d12::select_sampler_bank(next.Get(),0).copy);d3d12::reset_sampler_bank(samplers.Get());ensure(d3d12::select_sampler_bank(samplers.Get(),0).copy);
            sys_log.success("IMMUTABLE_RESOURCE_METADATA_PASS: driver allocation cached on resource identity; repeated fenced ownership budgets unchanged");
            sys_log.success("SAMPLER_BANK_REUSE_PASS: unchanged epoch reuses immutable bank; changed state, heap rotation and fenced reset allocate new ranges");
            sys_log.success("DIRECT_VERTEX_STREAM_PASS: two independent nonzero raw-SRV upload offsets; exact GPU pixels; no default-buffer copies or vertex transitions");
        }
