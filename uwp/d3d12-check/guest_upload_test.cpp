#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/D3D12ResolutionScale.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <bit>
#include <cmath>
#include <cstdio>
using namespace d3d12;
using Microsoft::WRL::ComPtr;
void need(bool value, const char* message)
{
	if (!value)
		throw std::runtime_error(message);
}
struct fixture
{
	ComPtr<ID3D12Device> device;
	ComPtr<ID3D12CommandQueue> queue;
	ComPtr<ID3D12CommandAllocator> alloc;
	ComPtr<ID3D12GraphicsCommandList> cmd;
	fixture()
	{
		auto pair = create_uwp_device();
		device = pair.first;
		queue = pair.second;
		transfer_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)));
		transfer_check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)));
		transfer_check(cmd->Close());
	}
	void begin()
	{
		transfer_check(alloc->Reset());
		transfer_check(cmd->Reset(alloc.Get(), nullptr));
		barriers::reset(cmd.Get());
	}
	std::vector<std::byte> run(const std::shared_ptr<gpu_transfer>& work, bool reused = false, ID3D12Resource* rawInput = nullptr)
	{
		begin();
		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_READBACK;
		auto desc = work->output->GetDesc();
		desc.Flags = D3D12_RESOURCE_FLAG_NONE;
		ComPtr<ID3D12Resource> read;
		transfer_check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&read)));
		if (reused)
		{
			D3D12_RESOURCE_BARRIER barrier{};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition = {work->output.Get(), 0, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
			barriers::record(cmd.Get(), 1, &barrier);
		}
		if (rawInput)
			cmd->CopyBufferRegion(work->input.Get(), 0, rawInput, 0, work->input->GetDesc().Width);
		record_gpu_transfer(cmd.Get(), *work);
		cmd->CopyBufferRegion(read.Get(), 0, work->output.Get(), 0, work->aligned_bytes);
		transfer_check(cmd->Close());
		ID3D12CommandList* list = cmd.Get();
		queue->ExecuteCommandLists(1, &list);
		ComPtr<ID3D12Fence> fence;
		transfer_check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
		auto event = CreateEventExW(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE);
		need(event != nullptr, "event");
		transfer_check(fence->SetEventOnCompletion(1, event));
		transfer_check(queue->Signal(fence.Get(), 1));
		const auto result = WaitForSingleObjectEx(event, 30000, FALSE);
		CloseHandle(event);
		need(result == WAIT_OBJECT_0, "GPU timeout");
		void* mapped = nullptr;
		transfer_check(read->Map(0, nullptr, &mapped));
		std::vector<std::byte> bytes(size_t(work->bytes));
		memcpy(bytes.data(), mapped, bytes.size());
		read->Unmap(0, nullptr);
		return bytes;
	}
};
// CPU reference layout: bit deposition per dimension, independently of the shader's address loop.
uint32_t morton(uint32_t x, uint32_t y, uint32_t z, unsigned w, unsigned h, unsigned d)
{
	unsigned result = 0, place = 0;
	for (unsigned bit = 0; bit < 16; bit++)
	{
		if ((1u << bit) < w)
			result |= ((x >> bit) & 1) << place++;
		if ((1u << bit) < h)
			result |= ((y >> bit) & 1) << place++;
		if ((1u << bit) < d)
			result |= ((z >> bit) & 1) << place++;
	}
	return result;
}
uint32_t cpu_value(unsigned mode, unsigned raw)
{
	if (mode == 10)
		return std::bit_cast<uint32_t>(float(raw) / 65535.f);
	if (mode == 11)
		return raw < 4096 ? std::bit_cast<uint32_t>(float(raw) * (1.f / 134217728.f)) : (raw << 11) + (111u << 23);
	if (mode == 12)
		return raw;
	if (mode == 13)
		return raw << 7;
	if (mode == 14)
		return std::bit_cast<uint32_t>(float(double(raw) / 16777215.));
	if (mode == 15)
		return (raw & 0xf81f) | ((raw & 0x3e0) << 1);
	if (mode == 16)
	{
		unsigned r = raw >> 11, g = (raw >> 6) & 31, b = (raw >> 1) & 31;
		return ((b * 527 + 23) >> 6) | (((g * 527 + 23) >> 6) << 8) | (((r * 527 + 23) >> 6) << 16) | ((raw & 1) ? 0xff000000u : 0);
	}
	return 0;
}
int main()
{
	try
	{
		ComPtr<ID3D12Debug> debug;
		transfer_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
		debug->EnableDebugLayer();
		fixture f;
		unsigned cases = 0;
		uint64_t compared = 0;
		auto equal = [&](const std::vector<std::byte>& actual, const std::vector<std::byte>& expected, unsigned mode)
		{
			if (actual != expected)
			{
				for (size_t i = 0; i < actual.size(); i++)
					if (actual[i] != expected[i])
					{
						printf("MISMATCH mode=%u byte=%zu gpu=%u cpu=%u\n", mode, i, std::to_integer<unsigned>(actual[i]), std::to_integer<unsigned>(expected[i]));
						break;
					}
				throw std::runtime_error("GPU upload differs from CPU oracle");
			}
			cases++;
			compared += expected.size();
		};
		// Exhaust every E4M12, UNORM16 and 16-bit packed color encoding, and all 2^24 D24 codes.
		for (unsigned mode : {10u, 11u, 12u, 13u, 14u, 15u, 16u})
		{
			const unsigned stride = (mode == 10 || mode == 11 || mode == 15 || mode == 16) ? 2 : 4;
			const unsigned width = mode == 14 ? 4096 : 256, height = width, word = mode == 15 ? 2 : 4;
			std::vector<std::byte> guest(size_t(width) * height * stride), expected(size_t(width) * height * word);
			for (unsigned i = 0; i < width * height; i++)
			{
				unsigned raw = stride == 2 ? i : i * 257u & 0xffffff;
				if (mode == 14)
					raw = i;
				for (unsigned c = 0; c < stride; c++)
					guest[size_t(i) * stride + c] = std::byte(c < stride - (stride == 4) ? (raw >> ((stride - (stride == 4) - 1 - c) * 8)) : 193);
				const auto value = cpu_value(mode, raw);
				memcpy(expected.data() + size_t(i) * word, &value, word);
			}
			const guest_surface_source source{guest, width, height, stride, 1, transfer_codec(mode)};
			equal(f.run(prepare_gpu_upload(f.device.Get(), source, source.codec, width, height, word, width * word)), expected, mode);
		}
		// Every byte width, non-square Morton, border, pitch, volume, VTC tail groups and padded output.
		for (unsigned mode : {0u, 1u, 2u, 3u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u})
			for (unsigned layout : {0u, 1u, 2u})
				for (unsigned depth : {1u, 2u, 5u, 8u})
					for (unsigned border : {0u, 1u})
					{
						const bool pair = mode == 17 || mode == 18;
						if ((layout == 1 && !std::has_single_bit(depth)) || (layout == 2 && (mode || border)) || (pair && (layout || border)))
							continue;
						const unsigned stride = (mode == 10 || mode == 11 || mode == 15 || mode == 16) ? 2 : (mode == 0 ? 16 : 4), word = mode == 3 ? 1 : mode == 15 ? 2 :
						                                                                                                                              stride == 2    ? 4 :
						                                                                                                                                               stride;
						const unsigned width = border ? 5 : 8, height = border ? 3 : 4, sw = std::bit_ceil(width + border * 2) * std::max(stride, 4u) / 4, sh = std::bit_ceil(height + border * 2);
						const unsigned pitch = (pair ? (width + 1) / 2 : width + border * 2) * stride + 16, slice = pitch * (height + border * 2), outPitch = (width * word + 255) & ~255u;
						std::vector<std::byte> guest(layout == 1 ? size_t(sw) * sh * depth * std::min(stride, 4u) : layout == 2 ? size_t(width) * height * depth * stride :
																																  size_t(slice) * depth);
						for (size_t i = 0; i < guest.size(); i++)
							guest[i] = std::byte((i * 29 + i / 7 + 19) & 255);
						auto get = [&](unsigned x, unsigned y, unsigned z, unsigned c)
						{
							x += border;
							y += border;
							size_t at;
							if (layout == 1)
							{
								unsigned unit = std::min(stride, 4u);
								at = size_t(morton(x * (stride / unit) + c / unit, y, z, sw, sh, depth)) * unit + c % unit;
							}
							else if (layout == 2)
							{
								unsigned group = z / 4 * 4, n = std::min(4u, depth - group);
								at = (size_t(group) * width * height + (y * width + x) * n + z % 4) * stride + c;
							}
							else
								at = size_t(z) * slice + y * pitch + x * stride + c;
							return std::to_integer<unsigned>(guest.at(at));
						};
						std::vector<std::byte> expected(size_t(outPitch) * height * depth);
						for (unsigned z = 0; z < depth; z++)
							for (unsigned y = 0; y < height; y++)
								for (unsigned x = 0; x < width; x++)
								{
									auto* out = expected.data() + size_t(z * height + y) * outPitch + x * word;
									if (pair)
									{
										unsigned a = get(x / 2, y, z, 0), b = get(x / 2, y, z, 1), g = get(x / 2, y, z, 2), d = get(x / 2, y, z, 3);
										unsigned v = mode == 17 ? b | (d << 8) | ((x % 2 ? g : a) << 16) | 0xff000000u : a | (g << 8) | ((x % 2 ? d : b) << 16) | 0xff000000u;
										memcpy(out, &v, 4);
									}
									else if (mode >= 10)
									{
										unsigned raw = (get(x, y, z, 0) << 8) | get(x, y, z, 1);
										if (stride == 4)
											raw = (raw << 8) | get(x, y, z, 2);
										const auto v = cpu_value(mode, raw);
										memcpy(out, &v, word);
									}
									else if (mode == 3)
										out[0] = std::byte(get(x, y, z, 3));
									else
										for (unsigned c = 0; c < word; c++)
											out[c] = std::byte(get(x, y, z, mode == 1 ? c ^ 1 : mode == 2 ? c ^ 3 :
																											c));
								}
						guest_surface_source source{guest, width, height, stride, 1, transfer_codec(mode)};
						source.depth = depth;
						source.pitch = pitch;
						source.slice_pitch = slice;
						source.border = border;
						source.layout = layout;
						source.swizzle_width = sw;
						source.swizzle_height = sh;
						equal(f.run(prepare_gpu_upload(f.device.Get(), source, source.codec, width, height, word, outPitch)), expected, mode);
					}
		// Upload ring offsets, ordered scratch reuse and growth preserve earlier owners.
		{
			D3D12_HEAP_PROPERTIES heap{};
			heap.Type = D3D12_HEAP_TYPE_UPLOAD;
			const auto desc = CD3DX12_RESOURCE_DESC::Buffer(4096);
			ComPtr<ID3D12Resource> ring;
			transfer_check(f.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&ring)));
			std::shared_ptr<gpu_transfer> previous;
			for (unsigned iteration = 0; iteration < 3; ++iteration)
			{
				const unsigned height = iteration == 2 ? 30 : 7;
				std::vector<std::byte> raw(13 * height * 2), expected(256 * height);
				for (unsigned i = 0; i < 13 * height; i++)
				{
					unsigned v = (i * 733 + iteration * 257) & 65535;
					raw[i * 2] = std::byte(v >> 8);
					raw[i * 2 + 1] = std::byte(v);
					auto value = cpu_value(11, v);
					memcpy(expected.data() + (i / 13) * 256 + (i % 13) * 4, &value, 4);
				}
				guest_surface_source source{raw, 13, height, 2, 1, transfer_codec::guest_e4m12};
				auto work = prepare_gpu_upload(f.device.Get(), source, source.codec, 13, height, 4, 256, ring.Get(), 512 * (iteration + 1), previous ? previous->output.Get() : nullptr);
				const bool reused = previous && work->output == previous->output;
				need(iteration != 1 || reused, "Scratch not reused");
				need(iteration != 2 || !reused, "Scratch did not grow");
				equal(f.run(work, reused), expected, 11);
				previous = work;
			}
		}
		// DMA writeback keeps guest row pitch while swapping only texel components on GPU.
		for (unsigned stride : {1u, 2u, 4u, 8u, 16u})
		{
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
			footprint.Offset = 512;
			footprint.Footprint = {DXGI_FORMAT_UNKNOWN, 13, 5, 1, 256};
			const auto codec = stride == 1 ? transfer_codec::copy : stride == 2 || stride == 8 ? transfer_codec::swap16 :
			                                                                                     transfer_codec::swap32;
			transfer_transform transform{13, 5, 1, codec, 512};
			const auto size = 512 + 256 * 4 + 13 * stride;
			auto work = prepare_gpu_transfer(f.device.Get(), footprint, 5, 13 * stride, size, transform);
			auto raw = allocate_surface_reload_upload(f.device.Get(), work->input->GetDesc().Width);
			void* mapped;
			transfer_check(raw->Map(0, nullptr, &mapped));
			memset(mapped, 0xa5, size_t(raw->GetDesc().Width));
			std::vector<std::byte> expected(512 * 5);
			for (unsigned y = 0; y < 5; y++)
				for (unsigned x = 0; x < 13; x++)
					for (unsigned c = 0; c < stride; c++)
					{
						auto value = std::byte((x * 19 + y * 37 + c * 71) & 255);
						static_cast<std::byte*>(mapped)[512 + y * 256 + x * stride + c] = value;
						const unsigned lane = codec == transfer_codec::copy ? c : codec == transfer_codec::swap16 ? c ^ 1 :
						                                                                                            c ^ 3;
						expected[y * 512 + x * stride + lane] = value;
					}
			raw->Unmap(0, nullptr);
			equal(f.run(work, false, raw.Get()), expected, unsigned(codec));
		}
		// A pitch-clipped texture pads uncovered columns/rows/slices; it must never stretch the source.
		{
			std::vector<std::byte> guest(3 * 2 * 4), expected(256 * 5 * 3);
			for (size_t i = 0; i < guest.size(); ++i)
				guest[i] = std::byte(i * 29);
			for (unsigned y = 0; y < 2; y++)
				for (unsigned x = 0; x < 3; x++)
					for (unsigned c = 0; c < 4; c++)
						expected[y * 256 + x * 4 + c] = guest[(y * 3 + x) * 4 + (c ^ 3)];
			guest_surface_source source{guest, 3, 2, 4, 1, transfer_codec::swap32};
			source.rescale = false;
			source.output_depth = 3;
			equal(f.run(prepare_gpu_upload(f.device.Get(), source, source.codec, 8, 5, 4, 256)), expected, 2);
		}
		// Production surface restoration: GPU encoded guest vs independently decoded CPU baseline.
		for (unsigned samples : {1u, 2u, 4u})
			for (unsigned mode : {1u, 10u, 11u, 13u, 14u})
			{
				const bool depth = mode != 1;
				const unsigned sx = samples > 1 ? 2 : 1, sy = samples > 1 ? samples / 2 : 1, stride = (mode == 1 || mode == 10 || mode == 11) ? 2 : 4, word = depth ? 4 : 2;
				const unsigned width = 4 * sx, height = 3 * sy;
				std::vector<std::byte> guest(width * height * stride), decoded(width * height * word), stencil;
				if (mode == 13 || mode == 14)
					stencil.resize(width * height);
				for (unsigned i = 0; i < width * height; i++)
				{
					unsigned raw = stride == 2 ? (i * 731 + 37) & 65535 : (mode == 13 ? 0x7d0000 + i * 147 : i * 372341) & 0xffffff;
					guest[i * stride] = std::byte(raw >> (stride == 2 ? 8 : 16));
					guest[i * stride + 1] = std::byte(raw >> (stride == 2 ? 0 : 8));
					if (stride == 4)
					{
						guest[i * 4 + 2] = std::byte(raw);
						guest[i * 4 + 3] = std::byte(i * 17);
						stencil[i] = guest[i * 4 + 3];
					}
					const auto v = depth ? cpu_value(mode, raw) : raw;
					memcpy(decoded.data() + i * word, &v, word);
				}
				auto pixels = resize_guest_grid(decoded, 4, 3, 8, 6, word, samples);
				auto largeStencil = stencil.empty() ? stencil : resize_guest_grid(stencil, 4, 3, 8, 6, 1, samples);
				const auto format = depth ? (stencil.empty() ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_D32_FLOAT_S8X24_UINT) : DXGI_FORMAT_B5G6R5_UNORM;
				const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(depth ? (stencil.empty() ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_R32G8X24_TYPELESS) : format, 8, 6, 1, 1, samples, 0, depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
				const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
				const auto state = depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
				ComPtr<ID3D12Resource> a, b;
				transfer_check(f.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&a)));
				transfer_check(f.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&b)));
				guest_surface_source source{guest, width, height, stride, samples, transfer_codec(mode), !stencil.empty()};
				f.begin();
				auto old = restore_surface(f.device.Get(), f.cmd.Get(), a.Get(), format, pixels, largeStencil);
				const auto uploaded_before = transfer_cpu_upload_bytes.load();
				auto gpu = restore_surface(f.device.Get(), f.cmd.Get(), b.Get(), format, {}, {}, nullptr, &source);
				need(transfer_cpu_upload_bytes.load() - uploaded_before == guest.size(), "Surface input copied more than once");
				// Expansion owners below live through each fenced download.
				auto read = [&](ID3D12Resource* image, UINT plane)
				{
					if (samples > 1)
					{
						auto expanded = expand_samples(f.device.Get(), f.cmd.Get(), image, state, depth, plane);
						return download_plane(f.device.Get(), f.queue.Get(), f.cmd.Get(), expanded->image.Get(), D3D12_RESOURCE_STATE_GENERIC_READ, 0);
					}
					return download_plane(f.device.Get(), f.queue.Get(), f.cmd.Get(), image, state, plane);
				};
				auto first = read(a.Get(), 0);
				f.begin();
				auto second = read(b.Get(), 0);
				if (depth)
				{
					const size_t strideA = first.row_bytes / first.width, strideB = second.row_bytes / second.width;
					for (size_t i = 0; i < size_t(first.width) * first.height; i++)
						need(!memcmp(first.bytes.data() + i * strideA, second.bytes.data() + i * strideB, 4), "Restored GPU depth differs");
					cases++;
				}
				else
					equal(second.bytes, first.bytes, mode);
				if (!stencil.empty())
				{
					f.begin();
					auto firstStencil = read(a.Get(), 1);
					f.begin();
					auto secondStencil = read(b.Get(), 1);
					equal(secondStencil.bytes, firstStencil.bytes, 3);
				}
			}
		// Exact color paths preserve every payload bit, including NaNs and signed zero, after GPU scaling.
		for (auto format : {DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT})
		{
			const unsigned stride = format == DXGI_FORMAT_R8_UNORM ? 1 : format == DXGI_FORMAT_R8G8_UNORM     ? 2 :
			                                                         format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 :
			                                                         format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 :
			                                                                                                    4;
			const unsigned component = stride == 1 ? 1 : stride == 2 || stride == 8 ? 2 :
			                                                                          4;
			std::vector<std::byte> pixels(5 * 3 * stride);
			for (size_t i = 0; i < pixels.size(); i++)
				pixels[i] = std::byte((i * 57 + 19) & 255);
			if (component == 4)
			{
				const uint32_t values[]{0x7fc01234, 0x7f800001, 0x80000000, 0x7f800000, 0x00000001};
				for (size_t i = 0; i < pixels.size() / 4; i++)
					memcpy(pixels.data() + i * 4, &values[i % 5], 4);
			}
			auto guest = pixels;
			for (size_t i = 0; i < guest.size(); i += component)
				std::reverse(guest.begin() + i, guest.begin() + i + component);
			const auto expected = resize_guest_grid(pixels, 5, 3, 10, 6, stride);
			const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(format, 10, 6, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
			const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
			ComPtr<ID3D12Resource> image;
			transfer_check(f.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&image)));
			guest_surface_source source{guest, 5, 3, stride, 1, component == 4 ? transfer_codec::swap32 : component == 2 ? transfer_codec::swap16 :
																														   transfer_codec::copy};
			f.begin();
			auto restored = restore_surface(f.device.Get(), f.cmd.Get(), image.Get(), format, {}, {}, nullptr, &source);
			auto read = download_plane(f.device.Get(), f.queue.Get(), f.cmd.Get(), image.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, 0);
			equal(read.bytes, expected, unsigned(source.codec));
		}
		// Native planar copies, including selective Z24 depth/stencil updates.
		_putenv_s("RSX_D3D12_NATIVE_ZETA_RESTORE", "1");
		unsigned nativeCases = 0;
		for (unsigned type = 0; type < 4; ++type)
		{
			const DXGI_FORMAT formats[]{DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32G8X24_TYPELESS};
			const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(formats[type], 7, 5, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
			const auto plan = plan_raw_zeta_restore(f.device.Get(), desc);
			if (!plan.bytes)
				continue;
			const bool hasStencil = plan.plane_count == 2;
			const unsigned inputWord = type == 0 || type == 2 ? 2 : 4;
			const unsigned mode = type == 0 ? 1 : type == 1 ? 12 :
			                                  type == 2     ? 11 :
			                                                  13;
			for (unsigned selected = 0; selected < (hasStencil ? 3u : 1u); ++selected)
			{
				const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
				ComPtr<ID3D12Resource> a, b;
				transfer_check(f.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&a)));
				transfer_check(f.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&b)));
				std::vector<std::byte> raw(35 * inputWord), pixels(35 * plan.depth_word), stencil(hasStencil ? 35 : 0);
				for (unsigned i = 0; i < 35; ++i)
				{
					unsigned v = inputWord == 2 ? (i * 1673) & 65535 : mode == 13 ? 0x7d0000 + i * 17 :
					                                                                i * 372341;
					raw[i * inputWord] = std::byte(v >> (inputWord == 2 ? 8 : 16));
					raw[i * inputWord + 1] = std::byte(v >> (inputWord == 2 ? 0 : 8));
					if (inputWord == 4)
					{
						raw[i * 4 + 2] = std::byte(v);
						raw[i * 4 + 3] = std::byte(i * 17);
						stencil[i] = raw[i * 4 + 3];
					}
					auto value = mode == 1 ? v : cpu_value(mode, v);
					memcpy(pixels.data() + i * plan.depth_word, &value, plan.depth_word);
				}
				f.begin();
				auto initialA = restore_raw_zeta(f.device.Get(), f.cmd.Get(), a.Get(), plan, pixels, stencil);
				auto initialB = restore_raw_zeta(f.device.Get(), f.cmd.Get(), b.Get(), plan, pixels, stencil);
				// Different values make an accidental overwrite of the unselected plane visible.
				for (unsigned i = 0; i < 35; i++)
				{
					raw[i * inputWord] ^= std::byte(1);
					if (hasStencil)
					{
						raw[i * 4 + 3] ^= std::byte(0x5a);
						stencil[i] = raw[i * 4 + 3];
					}
					unsigned v = (std::to_integer<unsigned>(raw[i * inputWord]) << 8) | std::to_integer<unsigned>(raw[i * inputWord + 1]);
					if (inputWord == 4)
						v = (v << 8) | std::to_integer<unsigned>(raw[i * 4 + 2]);
					auto value = mode == 1 ? v : cpu_value(mode, v);
					memcpy(pixels.data() + i * plan.depth_word, &value, plan.depth_word);
				}
				const auto selection = selected == 1 ? zeta_restore_planes::depth_only : selected == 2 ? zeta_restore_planes::stencil_only :
				                                                                                         zeta_restore_planes::all;
				guest_surface_source source{raw, 7, 5, inputWord, 1, transfer_codec(mode), hasStencil};
				auto old = restore_raw_zeta(f.device.Get(), f.cmd.Get(), a.Get(), plan, selected == 2 ? std::span<const std::byte>{} : pixels, selected == 1 ? std::span<const std::byte>{} : stencil, selection);
				const auto planar_uploaded_before = transfer_cpu_upload_bytes.load();
				auto gpu = restore_raw_zeta(f.device.Get(), f.cmd.Get(), b.Get(), plan, {}, {}, selection, nullptr, &source);
				need(transfer_cpu_upload_bytes.load() - planar_uploaded_before == raw.size(), "Planar input copied more than once");
				auto first = download_plane(f.device.Get(), f.queue.Get(), f.cmd.Get(), a.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, 0);
				f.begin();
				auto second = download_plane(f.device.Get(), f.queue.Get(), f.cmd.Get(), b.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, 0);
				equal(second.bytes, first.bytes, mode);
				if (hasStencil)
				{
					f.begin();
					auto one = download_plane(f.device.Get(), f.queue.Get(), f.cmd.Get(), a.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, 1);
					f.begin();
					auto two = download_plane(f.device.Get(), f.queue.Get(), f.cmd.Get(), b.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, 1);
					equal(two.bytes, one.bytes, 3);
				}
				nativeCases++;
			}
		}
		ComPtr<ID3D12InfoQueue> info;
		transfer_check(f.device.As(&info));
		unsigned errors = 0;
		for (UINT64 i = 0; i < info->GetNumStoredMessages(); i++)
		{
			SIZE_T size = 0;
			info->GetMessage(i, nullptr, &size);
			std::vector<char> data(size);
			auto* m = reinterpret_cast<D3D12_MESSAGE*>(data.data());
			info->GetMessage(i, m, &size);
			if (m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
			{
				errors++;
				fprintf(stderr, "SDK: %s\n", m->pDescription);
			}
		}
		need(!errors, "D3D12 validation errors");
		printf("GUEST_GPU_UPLOAD_PASS cases=%u byte_comparisons=%llu all_D24_codes=16777216 all_E4M12_codes=65536 native_planar_cases=%u SDK_errors=%u\n", cases, compared, nativeCases, errors);
		return 0;
	}
	catch (const std::exception& e)
	{
		fprintf(stderr, "GUEST_GPU_UPLOAD_FAIL: %s\n", e.what());
		return 1;
	}
}
