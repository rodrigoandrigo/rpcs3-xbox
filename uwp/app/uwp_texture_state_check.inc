
        {
            ensure(get_texture_format(CELL_GCM_TEXTURE_G8B8)==DXGI_FORMAT_R8G8_UNORM);
            ensure(get_texture_format(CELL_GCM_TEXTURE_COMPRESSED_HILO8)==DXGI_FORMAT_R8G8_UNORM);
            ensure(get_texture_format(CELL_GCM_TEXTURE_COMPRESSED_B8R8_G8R8)==DXGI_FORMAT_B8G8R8A8_UNORM);
            ensure(get_texture_format(CELL_GCM_TEXTURE_COMPRESSED_R8B8_R8G8)==DXGI_FORMAT_B8G8R8A8_UNORM);
            {
                std::ostringstream report;report<<"{\"formats\":[";bool first=true;
                for(u8 format : {u8(CELL_GCM_TEXTURE_B8),u8(CELL_GCM_TEXTURE_A1R5G5B5),u8(CELL_GCM_TEXTURE_A4R4G4B4),u8(CELL_GCM_TEXTURE_R5G6B5),u8(CELL_GCM_TEXTURE_A8R8G8B8),u8(CELL_GCM_TEXTURE_COMPRESSED_DXT1),u8(CELL_GCM_TEXTURE_COMPRESSED_DXT23),u8(CELL_GCM_TEXTURE_COMPRESSED_DXT45),u8(CELL_GCM_TEXTURE_G8B8),u8(CELL_GCM_TEXTURE_R6G5B5),u8(CELL_GCM_TEXTURE_DEPTH24_D8),u8(CELL_GCM_TEXTURE_DEPTH24_D8_FLOAT),u8(CELL_GCM_TEXTURE_DEPTH16),u8(CELL_GCM_TEXTURE_DEPTH16_FLOAT),u8(CELL_GCM_TEXTURE_X16),u8(CELL_GCM_TEXTURE_Y16_X16),u8(CELL_GCM_TEXTURE_Y16_X16_FLOAT),u8(CELL_GCM_TEXTURE_X32_FLOAT),u8(CELL_GCM_TEXTURE_R5G5B5A1),u8(CELL_GCM_TEXTURE_W16_Z16_Y16_X16_FLOAT),u8(CELL_GCM_TEXTURE_W32_Z32_Y32_X32_FLOAT),u8(CELL_GCM_TEXTURE_D1R5G5B5),u8(CELL_GCM_TEXTURE_D8R8G8B8),u8(CELL_GCM_TEXTURE_COMPRESSED_B8R8_G8R8),u8(CELL_GCM_TEXTURE_COMPRESSED_R8B8_R8G8),u8(CELL_GCM_TEXTURE_COMPRESSED_HILO8),u8(CELL_GCM_TEXTURE_COMPRESSED_HILO_S8)})
                {
                    const auto host=get_texture_format(format);D3D12_FEATURE_DATA_FORMAT_SUPPORT support{host};
                    CHECK_HRESULT(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support)));
                    const UINT required=D3D12_FORMAT_SUPPORT1_TEXTURE2D|D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE;
                    ensure((support.Support1&required)==required);
                    if(!first)report<<',';first=false;
                    report<<"{\"guest\":"<<UINT(format)<<",\"host\":"<<UINT(host)<<",\"support1\":"<<UINT(support.Support1)<<'}';
                }
                report<<"],\"result\":\"PASS\"}";fs::write_file(g_local_dir+"texture-format-support.json",fs::rewrite,report.str());
                sys_log.success("TEXTURE_FORMAT_SUPPORT_PASS: 27 native memory texture mappings support 2D shader sampling on this device");
            }
            CD3DX12_DESCRIPTOR_RANGE ranges[2];ranges[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0);ranges[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0);
            CD3DX12_ROOT_PARAMETER parameters[2];parameters[0].InitAsDescriptorTable(1,&ranges[0]);parameters[1].InitAsDescriptorTable(1,&ranges[1]);
            D3D12_ROOT_SIGNATURE_DESC rd{2,parameters};ComPtr<ID3DBlob> blob,errors,shader;ComPtr<ID3D12RootSignature> root;
            CHECK_HRESULT(D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors));
            CHECK_HRESULT(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
            const char source[]=R"(Texture2D<float4> input:register(t0);RWTexture2D<float4> output:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){uint w,h;output.GetDimensions(w,h);if(id.x<w&&id.y<h)output[id.xy]=input.Load(int3(id.xy,0));})";
            CHECK_HRESULT(D3DCompile(source,sizeof(source)-1,nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&shader,&errors));
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.CS={shader->GetBufferPointer(),shader->GetBufferSize()};ComPtr<ID3D12PipelineState> pipeline;
            CHECK_HRESULT(device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&pipeline)));
            unsigned cases=0;
            for(u8 format : {u8(CELL_GCM_TEXTURE_G8B8),u8(CELL_GCM_TEXTURE_COMPRESSED_HILO8),u8(CELL_GCM_TEXTURE_COMPRESSED_HILO_S8),u8(CELL_GCM_TEXTURE_COMPRESSED_B8R8_G8R8),u8(CELL_GCM_TEXTURE_COMPRESSED_R8B8_R8G8),u8(CELL_GCM_TEXTURE_R5G5B5A1),u8(CELL_GCM_TEXTURE_DEPTH16),u8(CELL_GCM_TEXTURE_DEPTH16_FLOAT),u8(CELL_GCM_TEXTURE_DEPTH24_D8),u8(CELL_GCM_TEXTURE_DEPTH24_D8_FLOAT),u8(CELL_GCM_TEXTURE_A1R5G5B5),u8(CELL_GCM_TEXTURE_D1R5G5B5),u8(CELL_GCM_TEXTURE_A4R4G4B4),u8(CELL_GCM_TEXTURE_R5G6B5)})
            for(auto dimensions : {std::pair{3u,3u},std::pair{5u,2u},std::pair{256u,1u}})
            {
                const auto [w,h]=dimensions;const bool packed=format==CELL_GCM_TEXTURE_COMPRESSED_B8R8_G8R8||format==CELL_GCM_TEXTURE_COMPRESSED_R8B8_R8G8;
                const bool color16=format==CELL_GCM_TEXTURE_A1R5G5B5||format==CELL_GCM_TEXTURE_D1R5G5B5||format==CELL_GCM_TEXTURE_A4R4G4B4||format==CELL_GCM_TEXTURE_R5G6B5;
                const bool d16=format==CELL_GCM_TEXTURE_DEPTH16||format==CELL_GCM_TEXTURE_DEPTH16_FLOAT;
                const bool d24=format==CELL_GCM_TEXTURE_DEPTH24_D8||format==CELL_GCM_TEXTURE_DEPTH24_D8_FLOAT;
                const bool depth_format=d16||d24;const UINT guest_bytes=packed||d24?4:2;
                const UINT blocks=packed?(w+1)/2:w;std::vector<std::byte> guest(blocks*h*guest_bytes);std::vector<u8> expected(w*h*4);
                for(UINT y=0;y<h;++y)for(UINT x=0;x<blocks;++x)
                {
                    const u8 hi=31+(x+y)%40,lo=73+(x+y)%40;
                    if(depth_format)
                    {
                        // Independent reference values spanning low, mid and high depth; stencil must not affect depth.
                        const UINT variant=(x+y)%3;u32 raw=0;float value=0;
                        if(format==CELL_GCM_TEXTURE_DEPTH16){raw=variant==0?0:variant==1?0x8000:0xffff;value=float(raw)/65535.f;}
                        else if(format==CELL_GCM_TEXTURE_DEPTH16_FLOAT){raw=variant==0?0:variant==1?0xf000:0xffff;value=variant==0?0.f:variant==1?.5f:float(8191)/8192.f;}
                        else if(format==CELL_GCM_TEXTURE_DEPTH24_D8){raw=((variant==0?0u:variant==1?0x800000u:0xffffffu)<<8)|0xa5u;value=variant==0?0.f:variant==1?float(0x800000)/float(0xffffff):1.f;}
                        else {const u32 bits=variant==0?0:variant==1?0x3f000000u:0x3f800000u;raw=((bits>>7)<<8)|0x5au;value=variant==0?0.f:variant==1?.5f:1.f;}
                        for(UINT b=0;b<guest_bytes;++b)guest[(y*w+x)*guest_bytes+b]=std::byte((raw>>((guest_bytes-1-b)*8))&255);
                        const auto byte=static_cast<u8>(std::lround(value*255.f));for(UINT c=0;c<4;++c)expected[(y*w+x)*4+c]=byte;
                    }
                    else if(color16)
                    {
                        const bool rgba4=format==CELL_GCM_TEXTURE_A4R4G4B4,rgb565=format==CELL_GCM_TEXTURE_R5G6B5;
                        const UINT r=(x+y)%32,g=(x*3+y)%32,b=(x*7+y)%32;
                        const UINT a=(x+y)%2;
                        const u16 raw=rgba4?u16(((a?15:0)<<12)|((r&15)<<8)|((g&15)<<4)|(b&15)):
                            rgb565?u16((r<<11)|(g<<5)|b):u16(((format==CELL_GCM_TEXTURE_D1R5G5B5?0:a)<<15)|(r<<10)|(g<<5)|b);
                        guest[(y*w+x)*2]=std::byte(raw>>8);guest[(y*w+x)*2+1]=std::byte(raw&255);
                        expected[(y*w+x)*4+0]=static_cast<u8>(std::lround((rgba4?r&15:r)*255.f/(rgba4?15:31)));
                        expected[(y*w+x)*4+1]=static_cast<u8>(std::lround((rgba4?g&15:g)*255.f/(rgba4?15:rgb565?63:31)));
                        expected[(y*w+x)*4+2]=static_cast<u8>(std::lround((rgba4?b&15:b)*255.f/(rgba4?15:31)));
                        expected[(y*w+x)*4+3]=rgb565||format==CELL_GCM_TEXTURE_D1R5G5B5?255:a?255:0;
                    }
                    else if(packed)
                    {
                        const u8 r0=41+(x+y)%40,r1=91+(x+y)%40,b=17,g=67;
                        const u8 bytes0[]{b,r0,g,r1},bytes1[]{r0,b,r1,g};
                        const auto* bytes=format==CELL_GCM_TEXTURE_COMPRESSED_B8R8_G8R8?bytes0:bytes1;
                        std::memcpy(guest.data()+(y*blocks+x)*4,bytes,4);
                        for(UINT p=0;p<2&&x*2+p<w;++p){const u8 rgba[]{p?r1:r0,g,b,255};std::memcpy(expected.data()+(y*w+x*2+p)*4,rgba,4);}
                    }
                    else if(format==CELL_GCM_TEXTURE_R5G5B5A1)
                    {
                        const u16 value=(u16((x+y)%32)<<11)|(u16((x*3+y)%32)<<6)|(u16((x*7+y)%32)<<1)|1;
                        guest[(y*w+x)*2]=std::byte(value>>8);guest[(y*w+x)*2+1]=std::byte(value&255);
                        for(unsigned c=0;c<3;++c){const auto lane=(value>>(11-c*5))&31;expected[(y*w+x)*4+c]=static_cast<u8>((lane<<3)|(lane>>2));}expected[(y*w+x)*4+3]=255;
                    }
                    else
                    {
                        guest[(y*w+x)*2]=std::byte(hi);guest[(y*w+x)*2+1]=std::byte(lo);
                        const bool g8=format==CELL_GCM_TEXTURE_G8B8;
                        const auto convert=[&](u8 v){return format==CELL_GCM_TEXTURE_COMPRESSED_HILO_S8?static_cast<u8>(std::lround(v*255.f/127.f)):v;};
                        const u8 rgba[]{convert(g8?lo:hi),convert(g8?hi:lo),convert(g8?lo:hi),convert(g8?hi:lo)};
                        std::memcpy(expected.data()+(y*w+x)*4,rgba,4);
                    }
                }
                fs::write_file(g_local_dir+"texture-probe-progress.txt",fs::rewrite,fmt::format("format=%u %ux%u",u32(format),w,h));
                const auto input_desc=CD3DX12_RESOURCE_DESC::Tex2D(get_texture_format(format),w,h,1,1);
                const auto output_desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,w,h,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
                const auto heap=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> input,output,upload;
                CHECK_HRESULT(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&input_desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&input)));
                CHECK_HRESULT(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&output_desc,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&output)));
                const auto plan=d3d12::plan_texture_upload(device.Get(),input_desc,1);const auto buffer=CD3DX12_RESOURCE_DESC::Buffer(plan.bytes);const auto host=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);
                CHECK_HRESULT(device->CreateCommittedResource(&host,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)));
                void* bytes=nullptr;CHECK_HRESULT(upload->Map(0,nullptr,&bytes));std::memset(bytes,0,plan.bytes);
                rsx::subresource_layout layout{};layout.data={guest.data(),guest.size()};layout.width_in_texel=w;layout.height_in_texel=h;layout.width_in_block=blocks;layout.height_in_block=h;layout.depth=1;layout.pitch_in_block=blocks;
                rsx::texture_uploader_capabilities caps{};caps.supports_dxt=true;caps.alignment=256;
                const auto conversion=d3d12::upload_texture(std::span<std::byte>(static_cast<std::byte*>(bytes),plan.bytes),layout,format,false,caps);ensure(!conversion.require_upload&&!conversion.require_swap&&!conversion.require_deswizzle);upload->Unmap(0,nullptr);
                ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
                CHECK_HRESULT(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
                CHECK_HRESULT(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
                const auto to=CD3DX12_TEXTURE_COPY_LOCATION(input.Get(),0);const auto from=CD3DX12_TEXTURE_COPY_LOCATION(upload.Get(),plan.footprints[0]);commands->CopyTextureRegion(&to,0,0,0,&from,nullptr);
                D3D12_RESOURCE_BARRIER barrier=CD3DX12_RESOURCE_BARRIER::Transition(input.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                d3d12::barriers::record(commands.Get(),1,&barrier);d3d12::barriers::record(commands.Get(),1,&barrier); // duplicate, safely elided
                barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;d3d12::barriers::record(commands.Get(),1,&barrier); // stale before, corrected within list
                barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_SOURCE;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;d3d12::barriers::record(commands.Get(),1,&barrier);
                D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,2,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};ComPtr<ID3D12DescriptorHeap> descriptors;CHECK_HRESULT(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&descriptors)));
                const auto stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                D3D12_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=input_desc.Format;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;srv.Shader4ComponentMapping=depth_format?D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0,0,0,0):get_portable_texture_mapping(format);
                device->CreateShaderResourceView(input.Get(),&srv,descriptors->GetCPUDescriptorHandleForHeapStart());D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};uav.Format=output_desc.Format;uav.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
                device->CreateUnorderedAccessView(output.Get(),nullptr,&uav,CD3DX12_CPU_DESCRIPTOR_HANDLE(descriptors->GetCPUDescriptorHandleForHeapStart(),1,stride));
                ID3D12DescriptorHeap* heaps[]{descriptors.Get()};commands->SetDescriptorHeaps(1,heaps);commands->SetComputeRootSignature(root.Get());commands->SetPipelineState(pipeline.Get());
                commands->SetComputeRootDescriptorTable(0,descriptors->GetGPUDescriptorHandleForHeapStart());commands->SetComputeRootDescriptorTable(1,CD3DX12_GPU_DESCRIPTOR_HANDLE(descriptors->GetGPUDescriptorHandleForHeapStart(),1,stride));commands->Dispatch((w+7)/8,(h+7)/8,1);
                const auto pixels=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,0);
                ensure(pixels.bytes.size()==expected.size());
                for(size_t i=0;i<expected.size();++i)if(std::abs(int(std::to_integer<u8>(pixels.bytes[i]))-int(expected[i]))>1)throw std::runtime_error(fmt::format("Texture pixel mismatch fmt=%u byte=%llu actual=%u expected=%u",u32(format),u64(i),u32(std::to_integer<u8>(pixels.bytes[i])),u32(expected[i])));
                const auto tracked=d3d12::barriers::get(commands.Get());ensure(tracked&&tracked->corrected>=2&&tracked->skipped>=1);
                fs::write_file(g_local_dir+"resource-state-regression.json",fs::rewrite,d3d12::barriers::json(commands.Get()));
                ++cases;
            }
            // Mips, cube layers and shrinking 3D depth use the same actual host footprint planner.
            const auto cube=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_B8G8R8A8_UNORM,5,3,6,3);
            const auto cube_plan=d3d12::plan_texture_upload(device.Get(),cube,18);ensure(cube_plan.footprints.size()==18);
            const auto volume=CD3DX12_RESOURCE_DESC::Tex3D(DXGI_FORMAT_R8G8_UNORM,9,7,3,2);
            const auto volume_plan=d3d12::plan_texture_upload(device.Get(),volume,2);ensure(volume_plan.footprints[0].Footprint.Depth==3&&volume_plan.footprints[1].Footprint.Depth==1);
            {
                const auto heap=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
                const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R24G8_TYPELESS,8,8,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
                ComPtr<ID3D12Resource> depth;ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
                CHECK_HRESULT(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&depth)));
                CHECK_HRESULT(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
                CHECK_HRESULT(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
                D3D12_RESOURCE_BARRIER barrier=CD3DX12_RESOURCE_BARRIER::Transition(depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_COPY_SOURCE,0);
                d3d12::barriers::record(commands.Get(),1,&barrier);
                barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_GENERIC_READ;
                d3d12::barriers::record(commands.Get(),1,&barrier);
                barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_GENERIC_READ;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_DEPTH_WRITE;
                d3d12::barriers::record(commands.Get(),1,&barrier);
                const auto tracked=d3d12::barriers::get(commands.Get());ensure(tracked->resources.at(depth.Get()).states.size()==2&&tracked->corrected>=1);
                CHECK_HRESULT(commands->Close());ID3D12CommandList* lists[]{commands.Get()};queue->ExecuteCommandLists(1,lists);
                ComPtr<ID3D12Fence> fence;CHECK_HRESULT(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
                HANDLE event=CreateEventEx(nullptr,nullptr,0,EVENT_ALL_ACCESS);ensure(event);CHECK_HRESULT(queue->Signal(fence.Get(),1));CHECK_HRESULT(fence->SetEventOnCompletion(1,event));
                ensure(WaitForSingleObjectEx(event,30000,FALSE)==WAIT_OBJECT_0);CloseHandle(event);
                fs::write_file(g_local_dir+"resource-planes-regression.json",fs::rewrite,d3d12::barriers::json(commands.Get()));
            }
            sys_log.success("PORTABLE_TEXTURE_FORMATS_PASS: %u real shared-uploader/GPU-load/readback cases; RG8, signed HILO, decoded pairs and RGB5A1",cases);
            sys_log.success("RESOURCE_TRANSITIONS_PASS: duplicate and stale before states corrected within recording list; host footprints cover mips, cube and 3D depth");
#include "uwp_barrier_validation_check.inc"
            ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))
            {
                for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i)
                {
                    SIZE_T size=0;CHECK_HRESULT(messages->GetMessage(i,nullptr,&size));std::vector<std::byte> buffer(size);
                    auto* message=reinterpret_cast<D3D12_MESSAGE*>(buffer.data());CHECK_HRESULT(messages->GetMessage(i,message,&size));
                    if(message->Severity==D3D12_MESSAGE_SEVERITY_ERROR||message->Severity==D3D12_MESSAGE_SEVERITY_CORRUPTION)
                        throw std::runtime_error(message->pDescription);
                }
                messages->ClearStoredMessages();
            }
        }
