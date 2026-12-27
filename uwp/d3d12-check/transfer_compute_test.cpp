#include "Emu/RSX/D3D12/D3D12TransferCompute.h"
#include "Emu/RSX/D3D12/D3D12ResolutionScale.h"
#include "Emu/RSX/D3D12/D3D12DepthPacking.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include <d3d12sdklayers.h>
#include <vector>
#include <bit>
#include <cmath>
#include <cstdio>
using namespace d3d12;
using Microsoft::WRL::ComPtr;
void require(bool v, const char* m)
{
	if (!v)
		throw std::runtime_error(m);
}
uint16_t e4(float f)
{
	if (!(f > 0))
		return 0;
	if (f >= std::bit_cast<float>(0x3f7ff800u))
		return 65535;
	if (f < 1.f / 32768)
		return uint16_t(double(f) * 134217728. + .5);
	return uint16_t(((std::bit_cast<uint32_t>(f) - (111u << 23)) + 0x400) >> 11);
}
int main()
{
	try
	{
		ComPtr<ID3D12Debug> debug;
		transfer_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
		debug->EnableDebugLayer();
		auto [device, queue] = create_uwp_device();
		ComPtr<ID3D12InfoQueue> info;
		transfer_check(device.As(&info));
		unsigned cases = 0;
		uint64_t comparisons = 0;
		uint32_t rng = 123;
		for (UINT samples : {1u, 2u, 4u})
			for (UINT mode = 0; mode <= 9; mode++)
				for (UINT stride : {1u, 2u, 4u, 8u, 16u})
				{
					if ((mode >= 5 && stride != 4 && !(mode == 8 && stride == 8)) || (mode == 3 && stride != 4) || (mode == 4 && stride != 8) || (mode == 1 && stride % 2) || (mode == 2 && stride % 4))
						continue;
					const UINT sx = samples > 1 ? 2 : 1, sy = samples > 1 ? samples / 2 : 1;
					const bool sweep = samples == 1 && mode >= 5;
					const UINT sw = sweep ? 256 : 37, sh = sweep ? 256 : 19, dw = sweep ? 256 : 23, dh = sweep ? 256 : 13;
					D3D12_PLACED_SUBRESOURCE_FOOTPRINT f{};
					f.Offset = 512;
					f.Footprint.Width = sw * sx;
					f.Footprint.Height = sh * sy;
					f.Footprint.Depth = 1;
					f.Footprint.RowPitch = (f.Footprint.Width * stride + 255) & ~255u;
					const UINT64 size = f.Offset + uint64_t(f.Footprint.RowPitch) * f.Footprint.Height;
					transfer_transform cfg{dw * sx, dh * sy, samples, transfer_codec(mode)};
					auto work = prepare_gpu_transfer(device.Get(), f, f.Footprint.Height, uint64_t(f.Footprint.Width) * stride, size, cfg);
					std::vector<std::byte> packed(size_t(f.Footprint.Width) * f.Footprint.Height * stride);
					for (auto& b : packed)
					{
						rng = rng * 1664525 + 1013904223;
						b = std::byte(rng >> 24);
					}
					if (mode >= 5)
						for (size_t i = 0; i < packed.size() / 4; i++)
						{
							float v = sweep ? float(i % 65536) / 65535.f : float(i % 701) / 700.f;
							uint32_t bits = std::bit_cast<uint32_t>(v);
							if (mode == 6)
							{
								const uint32_t choices[]{0, 0x80000000, 0x7fc00000, 0x7f800000, 0x37ffffff, 0x38000000, 0x3f7ff7ff, 0x3f7ff800, 0x32000000};
								bits = i % 3 ? ((rng = rng * 1664525 + 1013904223) & 0x7fffffff) : choices[i % 9];
							}
							if (mode == 9)
							{
								if (i % 2)
									bits = (rng = rng * 1664525 + 1013904223) % 0x3f800001u;
							}
							memcpy(packed.data() + i * 4, &bits, 4);
						}
					auto resized = resize_guest_grid(packed, sw, sh, dw, dh, stride, samples);
					std::vector<std::byte> expected(size_t(work->bytes));
					const size_t pixels = size_t(dw * sx) * dh * sy;
					for (size_t i = 0; i < pixels; i++)
					{
						auto* in = resized.data() + i * stride;
						auto* out = expected.data() + i * work->constants[5];
						if (mode <= 2)
						{
							for (UINT c = 0; c < stride; c++)
							{
								UINT k = mode == 1 ? (c ^ 1) : mode == 2 ? (c ^ 3) :
								                                           c;
								out[c] = in[k];
							}
						}
						else if (mode <= 4)
							out[0] = in[mode == 3 ? 3 : 4];
						else
						{
							uint32_t b;
							memcpy(&b, in, 4);
							float v = std::bit_cast<float>(b);
							uint32_t z = 0;
							if (mode == 5)
								z = uint32_t(std::lround(std::clamp(v, 0.f, 1.f) * 65535.f));
							if (mode == 6)
								z = e4(v);
							if (mode == 7)
								z = b;
							if (mode == 8)
								z = b >> 7;
							if (mode == 9)
								z = uint32_t(std::llround(std::clamp(double(v), 0., 1.) * 16777215.));
							if (mode <= 6)
							{
								out[0] = std::byte(z >> 8);
								out[1] = std::byte(z);
							}
							else
							{
								out[0] = std::byte(z >> 16);
								out[1] = std::byte(z >> 8);
								out[2] = std::byte(z);
								out[3] = std::byte(0);
							}
						}
					}
					ComPtr<ID3D12Resource> upload, readback;
					D3D12_HEAP_PROPERTIES heap{};
					heap.Type = D3D12_HEAP_TYPE_UPLOAD;
					auto desc = work->input->GetDesc();
					transfer_check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)));
					void* map;
					transfer_check(upload->Map(0, nullptr, &map));
					memset(map, 0xa5, size_t(desc.Width));
					for (UINT y = 0; y < f.Footprint.Height; y++)
						memcpy(static_cast<char*>(map) + f.Offset + y * f.Footprint.RowPitch, packed.data() + size_t(y) * f.Footprint.Width * stride, size_t(f.Footprint.Width) * stride);
					upload->Unmap(0, nullptr);
					heap.Type = D3D12_HEAP_TYPE_READBACK;
					desc.Width = work->aligned_bytes;
					transfer_check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
					ComPtr<ID3D12CommandAllocator> alloc;
					ComPtr<ID3D12GraphicsCommandList> cmd;
					transfer_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)));
					transfer_check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)));
					cmd->CopyBufferRegion(work->input.Get(), 0, upload.Get(), 0, work->input->GetDesc().Width);
					record_gpu_transfer(cmd.Get(), *work);
					cmd->CopyBufferRegion(readback.Get(), 0, work->output.Get(), 0, work->aligned_bytes);
					transfer_check(cmd->Close());
					ID3D12CommandList* lists[]{cmd.Get()};
					queue->ExecuteCommandLists(1, lists);
					ComPtr<ID3D12Fence> fence;
					transfer_check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
					HANDLE event = CreateEventExW(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE);
					require(event != nullptr, "event");
					transfer_check(fence->SetEventOnCompletion(1, event));
					transfer_check(queue->Signal(fence.Get(), 1));
					auto waited = WaitForSingleObjectEx(event, 10000, FALSE);
					CloseHandle(event);
					require(waited == WAIT_OBJECT_0, "GPU timeout");
					transfer_check(readback->Map(0, nullptr, &map));
					const bool equal = memcmp(map, expected.data(), expected.size()) == 0;
					if (!equal)
					{
						auto* actual = static_cast<unsigned char*>(map);
						for (size_t j = 0; j < expected.size(); j++)
							if (actual[j] != std::to_integer<unsigned>(expected[j]))
							{
								printf("MISMATCH samples=%u mode=%u stride=%u byte=%zu gpu=%u cpu=%u\n", samples, mode, stride, j, actual[j], std::to_integer<unsigned>(expected[j]));
								break;
							}
					}
					readback->Unmap(0, nullptr);
					require(equal, "GPU transfer differs from CPU oracle");
					++cases;
					comparisons += expected.size();
				}
		unsigned errors = 0;
		for (UINT64 i = 0; i < info->GetNumStoredMessages(); i++)
		{
			SIZE_T bytes = 0;
			info->GetMessage(i, nullptr, &bytes);
			std::vector<char> data(bytes);
			auto* m = reinterpret_cast<D3D12_MESSAGE*>(data.data());
			info->GetMessage(i, m, &bytes);
			if (m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
			{
				++errors;
				fprintf(stderr, "SDK: %s\n", m->pDescription);
			}
		}
		require(!errors, "D3D12 validation error");
		printf("GPU_TRANSFER_PASS cases=%u byte_comparisons=%llu dispatches=%llu SDK_errors=%u\n", cases, comparisons, transfer_gpu_dispatches.load(), errors);
		return 0;
	}
	catch (const std::exception& e)
	{
		fprintf(stderr, "GPU_TRANSFER_FAIL: %s\n", e.what());
		return 1;
	}
}
