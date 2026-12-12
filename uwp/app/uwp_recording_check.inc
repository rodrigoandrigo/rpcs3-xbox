
        {
            ComPtr<ID3D12PipelineState> pipeline;
            CHECK_HRESULT(device->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&pipeline)));
            const auto heap=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
            const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,16,16,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            ComPtr<ID3D12Resource> target,index;
            CHECK_HRESULT(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&target)));
            ComPtr<ID3D12DescriptorHeap> views;D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1};
            CHECK_HRESULT(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)));
            const auto rtv=views->GetCPUDescriptorHandleForHeapStart();device->CreateRenderTargetView(target.Get(),nullptr,rtv);
            const auto upload=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);const auto buffer=CD3DX12_RESOURCE_DESC::Buffer(12);
            CHECK_HRESULT(device->CreateCommittedResource(&upload,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&index)));
            void* mapped=nullptr;CHECK_HRESULT(index->Map(0,nullptr,&mapped));const u32 indices[]{0,1,2};std::memcpy(mapped,indices,12);index->Unmap(0,nullptr);
            for(bool restore : {false,true})
            {
                if(!restore&&!validation_available)continue;
                ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
                CHECK_HRESULT(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
                CHECK_HRESULT(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),pipeline.Get(),IID_PPV_ARGS(&commands)));
                commands->SetGraphicsRootSignature(root.Get());commands->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
                const D3D12_VIEWPORT viewport{0,0,16,16,0,1};const D3D12_RECT clip{0,0,16,16};
                commands->RSSetViewports(1,&viewport);commands->RSSetScissorRects(1,&clip);commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                const D3D12_INDEX_BUFFER_VIEW ib{index->GetGPUVirtualAddress(),12,DXGI_FORMAT_R32_UINT};
                if(restore)commands->IASetIndexBuffer(&ib);
                commands->DrawIndexedInstanced(3,1,0,0,0);
                const auto result=commands->Close();
                if(!restore)
                {
                    bool diagnosed=FAILED(result);
                    ComPtr<ID3D12InfoQueue> messages;
                    if(SUCCEEDED(device.As(&messages)))for(UINT64 i=0;i<messages->GetNumStoredMessages();++i)
                    {
                        SIZE_T bytes=0;messages->GetMessage(i,nullptr,&bytes);std::vector<u8> data(bytes);
                        auto* message=reinterpret_cast<D3D12_MESSAGE*>(data.data());
                        if(SUCCEEDED(messages->GetMessage(i,message,&bytes)))
                        {
                            sys_log.notice("INDEX_NEGATIVE_CONTROL: id=%u severity=%u %s",static_cast<unsigned>(message->ID),static_cast<unsigned>(message->Severity),message->pDescription);
                            diagnosed|=message->ID==D3D12_MESSAGE_ID_COMMAND_LIST_DRAW_INDEX_BUFFER_NOT_SET;
                        }
                    }
                    if(!diagnosed)throw std::runtime_error("Debug layer did not diagnose an absent index buffer");
                    sys_log.success("MISSING_INDEX_NEGATIVE_CONTROL_PASS: absent index diagnosed by SDK; Close HRESULT=0x%08x",static_cast<unsigned>(result));continue;
                }
                CHECK_HRESULT(result);ID3D12CommandList* lists[]{commands.Get()};queue->ExecuteCommandLists(1,lists);
                ComPtr<ID3D12Fence> fence;CHECK_HRESULT(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
                HANDLE event=CreateEventEx(nullptr,nullptr,0,EVENT_ALL_ACCESS);ensure(event);
                CHECK_HRESULT(queue->Signal(fence.Get(),1));CHECK_HRESULT(fence->SetEventOnCompletion(1,event));ensure(WaitForSingleObjectEx(event,30000,FALSE)==WAIT_OBJECT_0);CloseHandle(event);
                CHECK_HRESULT(device->GetDeviceRemovedReason());
            }
            ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))messages->ClearStoredMessages();
            sys_log.success("LATE_INDEX_REBIND_PASS: restored index binding closes and executes successfully; validation=%u",validation_available);
        }
