#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <winrt/base.h>
#include "Emu/RSX/D3D12/D3D12DisplayTransfer.h"
#include "Emu/RSX/D3D12/D3D12PostProcess.h"
#include <d3d11.h>
#include <cstdio>
#include <stdexcept>
#include <mutex>
#include <vector>
#include <thread>
#include <atomic>

using Microsoft::WRL::ComPtr;

int main()
{
    try
    {
        auto [device, queue] = d3d12::create_uwp_device();
        unsigned frames = 0, pipelined = 0, asynchronous = 0;
        ComPtr<ID3D12Resource> last_image;
        std::vector<std::uint8_t> retained_async;
        std::mutex expected_mutex;
        std::vector<std::pair<unsigned,unsigned>> expected;
        const auto consume = [&](d3d12::cpu_frame&& frame)
        {
            std::pair<unsigned,unsigned> dimensions;
            {
                std::lock_guard lock(expected_mutex);
                if (asynchronous>=expected.size()) throw std::runtime_error("Async frame duplicated");
                dimensions=expected[asynchronous];
                ++asynchronous;
            }
            if (frame.width!=dimensions.first || frame.height!=dimensions.second || frame.pixels.size()!=std::size_t(frame.width)*frame.height*4)
                throw std::runtime_error("Async frame order/dimensions mismatch");
            for (std::size_t i=0; i<frame.pixels.size(); i+=4)
                if (frame.pixels[i]!=191 || frame.pixels[i+1]!=128 || frame.pixels[i+2]!=64 || frame.pixels[i+3]!=255)
                    throw std::runtime_error("Async frame pixel mismatch");
            if (asynchronous == 1) retained_async = std::move(frame.pixels);
            Sleep(2); // Exercise bounded producer backpressure with a slow consumer.
        };
        for (const auto dimensions : {std::pair{1u, 1u}, std::pair{17u, 3u}, std::pair{257u, 5u}, std::pair{17u, 3u}, std::pair{1u, 1u}})
        {
            const auto width = dimensions.first;
            const auto height = dimensions.second;
            const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,
                width, height, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
            ComPtr<ID3D12Resource> image;
            winrt::check_hresult(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(image.GetAddressOf())));
            const D3D12_DESCRIPTOR_HEAP_DESC view_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
            ComPtr<ID3D12DescriptorHeap> views;
            winrt::check_hresult(device->CreateDescriptorHeap(&view_desc, IID_PPV_ARGS(views.GetAddressOf())));
            const auto view = views->GetCPUDescriptorHandleForHeapStart();
            device->CreateRenderTargetView(image.Get(), nullptr, view);
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> commands;
            winrt::check_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf())));
            winrt::check_hresult(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                IID_PPV_ARGS(commands.GetAddressOf())));
            const float color[]{0.25f, 0.5f, 0.75f, 1.f};
            commands->ClearRenderTargetView(view, color, 0, nullptr);
            const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(image.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commands->ResourceBarrier(1, &barrier);
            winrt::check_hresult(commands->Close());
            ID3D12CommandList* lists[]{commands.Get()};
            queue->ExecuteCommandLists(1, lists);
            // The production presentation function must wait for earlier work on
            // this queue, strip the SDK row padding and restore the resource state.
            ComPtr<ID3D12CommandQueue> other_queue;
            const D3D12_COMMAND_QUEUE_DESC queue_desc{D3D12_COMMAND_LIST_TYPE_DIRECT};
            winrt::check_hresult(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(other_queue.GetAddressOf())));
            for (unsigned repeat = 0; repeat < 4; ++repeat)
            {
                auto frame = d3d12::readback_uwp_frame(device.Get(), repeat < 2 ? queue.Get() : other_queue.Get(), image.Get());
                if (frame.width != width || frame.height != height || frame.pixels.size() != std::size_t(width) * height * 4)
                    throw std::runtime_error("Invalid frame dimensions/pitch");
                for (std::size_t i = 0; i < frame.pixels.size(); i += 4)
                    if (frame.pixels[i] != 191 || frame.pixels[i+1] != 128 || frame.pixels[i+2] != 64 || frame.pixels[i+3] != 255)
                        throw std::runtime_error("Incorrect RGBA to BGRA conversion or row padding");
                ++frames;
            }
            const auto verify = [&](const d3d12::cpu_frame& frame)
            {
                if (frame.width != width || frame.height != height || frame.pixels.size() != std::size_t(width)*height*4)
                    throw std::runtime_error("Pipelined dimensions changed or frame order lost");
                for (std::size_t i=0; i<frame.pixels.size(); i+=4)
                    if (frame.pixels[i]!=191 || frame.pixels[i+1]!=128 || frame.pixels[i+2]!=64 || frame.pixels[i+3]!=255)
                        throw std::runtime_error("Pipelined pixel data mismatch");
                ++pipelined;
            };
            for (unsigned repeat=0; repeat<4; ++repeat)
                if (auto frame=d3d12::pipeline_uwp_frame(device.Get(), repeat<2 ? queue.Get() : other_queue.Get(), image.Get())) verify(*frame);
            if (auto frame=d3d12::drain_uwp_frames()) verify(*frame);
            if (d3d12::drain_uwp_frames()) throw std::runtime_error("Pipeline drain duplicated a frame");
            last_image = image;
            for (unsigned repeat=0; repeat<8; ++repeat)
            {
                unsigned ticket;
                {std::lock_guard lock(expected_mutex); ticket=static_cast<unsigned>(expected.size());expected.emplace_back(width,height);}
                d3d12::enqueue_uwp_frame(device.Get(), repeat<4 ? queue.Get() : other_queue.Get(), image.Get(),[&,ticket](d3d12::cpu_frame&& frame)
                {
                    if(asynchronous!=ticket)throw std::runtime_error("Frame used another submission callback/overlay");
                    consume(std::move(frame));
                });
            }
        }
        d3d12::finish_uwp_frames();
        d3d12::finish_uwp_frames();
        bool callback_failure = false;
        try
        {
            d3d12::enqueue_uwp_frame(device.Get(),queue.Get(),last_image.Get(),[](d3d12::cpu_frame&&){throw std::runtime_error("Expected callback failure");});
            d3d12::finish_uwp_frames();
        }
        catch (const std::runtime_error&) {callback_failure=true;}
        if (!callback_failure) throw std::runtime_error("Async callback failure was lost");
        unsigned recovered = 0;
        d3d12::enqueue_uwp_frame(device.Get(),queue.Get(),last_image.Get(),[&](d3d12::cpu_frame&&){++recovered;});
        d3d12::finish_uwp_frames();
        if (recovered!=1) throw std::runtime_error("Async worker did not recover after failure");
        // Producer TLS cleanup must not join under Windows' loader lock.
        // The owner drains the queue after that producer exits instead.
        std::atomic<unsigned> orphaned_frames{0};
        std::thread producer([&]
        {
            d3d12::enqueue_uwp_frame(device.Get(),queue.Get(),last_image.Get(),[&](d3d12::cpu_frame&&)
            { Sleep(20); ++orphaned_frames; });
        });
        producer.join();
        d3d12::finish_uwp_frames(device.Get(),queue.Get());
        d3d12::finish_uwp_frames(device.Get(),queue.Get());
        if (orphaned_frames!=1) throw std::runtime_error("Queue owner failed to drain an exited producer");
        if (retained_async.size()!=4 || retained_async[0]!=191 || retained_async[3]!=255)
            throw std::runtime_error("Consumer-owned frame was overwritten by recycling");
        if (frames != 20 || pipelined != 20 || asynchronous != 40) throw std::runtime_error("Unexpected frame callback count");
        d3d12::spatial_pipelines spatial;
        for(UINT guest_width:{984u,1280u})
        {
            const UINT width=d3d12::display_extent(0,1920,guest_width),height=d3d12::display_extent(0,1080,720);
            ComPtr<ID3D12CommandAllocator> alloc;ComPtr<ID3D12GraphicsCommandList> cmd;
            winrt::check_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&alloc)));
            winrt::check_hresult(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc.Get(),nullptr,IID_PPV_ARGS(&cmd)));
            auto source_desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,guest_width,720,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
            ComPtr<ID3D12Resource> source;winrt::check_hresult(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&source_desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&source)));
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1};ComPtr<ID3D12DescriptorHeap> views;
            winrt::check_hresult(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)));
            auto rtv=views->GetCPUDescriptorHandleForHeapStart();device->CreateRenderTargetView(source.Get(),nullptr,rtv);
            const float color[]{.25f,.5f,.75f,0.f};cmd->ClearRenderTargetView(rtv,color,0,nullptr);
            auto pass=d3d12::run_spatial_pass(device.Get(),cmd.Get(),source.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,width,height,d3d12::spatial_pass::scale,spatial,d3d12::display_component_mapping());
            winrt::check_hresult(cmd->Close());ID3D12CommandList* lists[]{cmd.Get()};queue->ExecuteCommandLists(1,lists);
            auto frame=d3d12::readback_uwp_frame(device.Get(),queue.Get(),pass->image.Get());
            if(frame.width!=1920||frame.height!=1080)throw std::runtime_error("Guest dimensions were not adapted to host surface");
            for(size_t i=0;i<frame.pixels.size();i+=4)if(frame.pixels[i]!=191||frame.pixels[i+1]!=128||frame.pixels[i+2]!=64||frame.pixels[i+3]!=255)throw std::runtime_error("Host scaling changed color or opacity");
            // Reproduce the real shell's BGRA upload + same-size CopyResource.
            ComPtr<ID3D11Device> host;ComPtr<ID3D11DeviceContext> context;
            winrt::check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&host,nullptr,&context));
            D3D11_TEXTURE2D_DESC desc{};desc.Width=1920;desc.Height=1080;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.Usage=D3D11_USAGE_DEFAULT;
            D3D11_SUBRESOURCE_DATA data{frame.pixels.data(),frame.width*4,0};ComPtr<ID3D11Texture2D> texture,staging;
            winrt::check_hresult(host->CreateTexture2D(&desc,&data,&texture));desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            winrt::check_hresult(host->CreateTexture2D(&desc,nullptr,&staging));context->CopyResource(staging.Get(),texture.Get());
            D3D11_MAPPED_SUBRESOURCE map{};winrt::check_hresult(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
            for(UINT y=0;y<1080;++y)if(std::memcmp(static_cast<const unsigned char*>(map.pData)+y*map.RowPitch,frame.pixels.data()+y*1920*4,1920*4))throw std::runtime_error("Host display copy lost frame pixels");
            context->Unmap(staging.Get(),0);
        }
        std::puts("D3D12_HOST_PRESENTATION_PASS: 984x720 and 1280x720 -> 1920x1080, opaque RGB, D3D11 host upload/copy/readback");
        std::puts("D3D12_PRESENTATION_PASS: 20 synchronous + 20 pipelined + 40 async frames, per-frame callback/overlay ownership, FIFO order, slow consumer, error propagation/recovery, grow/shrink sizes, queue changes, BGRA conversion, padded rows, queue synchronization, repeat readback");
        return 0;
    }
    catch (const winrt::hresult_error& e)
    {
        std::fprintf(stderr, "D3D12 presentation failed: 0x%08x\n", unsigned(e.code().value));
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "%s\n", e.what());
    }
    return 1;
}
