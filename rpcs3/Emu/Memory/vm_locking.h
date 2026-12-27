#pragma once

#include "vm.h"
#include <span>
#include "Emu/RSX/Utils/rsx_utils.h"

class cpu_thread;
class shared_mutex;

namespace vm
{
	extern thread_local atomic_t<cpu_thread*>* g_tls_locked;

	enum range_lock_flags : u64
	{
		/* flags (3 bits, W + R + Reserved) */

		range_writable = 4ull << 61,
		range_readable = 2ull << 61,
		range_reserved = 1ull << 61,
		range_full_mask = 7ull << 61,

		/* flag combinations with special meaning */

		range_locked = 4ull << 61, // R+W as well, but being exclusively accessed (size extends addr)
		range_allocation = 0, // Allocation, no safe access, g_shmem may change at ANY location

		range_pos = 61,
		range_bits = 3,
	};

	extern atomic_t<u64, 128> g_range_lock_bits[2];

	extern atomic_t<u64> g_shmem[];

	// Register reader
	void passive_lock(cpu_thread& cpu);

	// Register range lock for further use
	atomic_t<u64, 128>* alloc_range_lock();

	void range_lock_internal(atomic_t<u64, 128>* range_lock, u32 begin, u32 size);

	// Lock memory range ignoring memory protection (Size!=0 also implies aligned begin)
	template <uint Size = 0>
	FORCE_INLINE void range_lock(atomic_t<u64, 128>* range_lock, u32 begin, u32 _size)
	{
		if constexpr (Size == 0)
		{
			if (begin >> 28 == rsx::constants::local_mem_base >> 28)
			{
				return;
			}
		}

		// Optimistic locking.
		// Note that we store the range we will be accessing, without any clamping.
		range_lock->store(begin | (u64{_size} << 32));

		// Old-style conditional constexpr
		const u32 size = Size ? Size : _size;

		if (Size == 1 || (begin % 4096 + size % 4096) / 4096 == 0 ? !vm::check_addr(begin) : !vm::check_addr(begin, vm::page_readable, size))
		{
			range_lock->release(0);
			range_lock_internal(range_lock, begin, _size);
			return;
		}

		#ifndef _MSC_VER
		__asm__(""); // Tiny barrier
		#endif

		if (!g_range_lock_bits[1]) [[likely]]
		{
			return;
		}

		// Fallback to slow path
		range_lock_internal(range_lock, begin, size);
	}

	// Release it
	void free_range_lock(atomic_t<u64, 128>*) noexcept;

	// Coarse runtime stamp for a staged group of private backing reads.
	// A matching value is not a substitute for pinning each source.
	u64 backing_mapping_revision() noexcept;

	// A short-lived pin on guest EAs, using the same reader slots as VM
	// access. Fail if a VM writer may already be changing the mapping;
	// never wait for it, fault a page in, or acquire the VM writer lock.
	// This is not a guest write reservation or renderer coherence lease.
	class mapped_range_pin
	{
		atomic_t<u64, 128>* m_range_lock = nullptr;
		u32 m_begin = 0;
		u32 m_size = 0;
		bool m_write = false;

	public:
		mapped_range_pin(u32 begin, u32 size, bool write) noexcept;
		mapped_range_pin(const mapped_range_pin&) = delete;
		mapped_range_pin& operator=(const mapped_range_pin&) = delete;
		~mapped_range_pin();

		// Identity of the guest VM allocation, distinct from the RSX IO
		// translation. A change elsewhere in a covered 1 MiB bucket may
		// also advance its revision. Only a live pin can sample it.
		static constexpr u32 backing_shift = 20;
		static constexpr u32 backing_revision_count(u32 begin, u32 size) noexcept
		{
			return size && u64(begin) + size <= (1ull << 32)
				? static_cast<u32>(((u64(begin) + size - 1) >> backing_shift) - (begin >> backing_shift) + 1)
				: 0;
		}
		// Refuse buckets containing VM allocations eligible for shared aliases.
		bool has_private_backing(u32 begin, u32 size) const noexcept;
		bool read_private_backing_revisions(u32 begin, u32 size, std::span<u64> revisions) const noexcept;
		// Finer identity for VM video only, indexed by actual 4 KiB pages.
		static constexpr u32 video_backing_shift = 12;
		static constexpr u32 video_backing_base = 0xc0000000u;
		static constexpr u32 video_backing_size = 0x10000000u;
		static constexpr u32 video_backing_revision_count(u32 begin, u32 size) noexcept
		{
			return size && begin >= video_backing_base &&
				u64(begin) + size <= u64(video_backing_base) + video_backing_size
				? static_cast<u32>(((u64(begin) + size - 1) >> video_backing_shift) - (begin >> video_backing_shift) + 1)
				: 0;
		}
		bool read_private_video_backing_revisions(u32 begin, u32 size, std::span<u64> revisions) const noexcept;
		bool prepare_host_write(u32 begin, u32 size) const;

		explicit operator bool() const noexcept { return m_range_lock != nullptr; }

		bool covers(u32 begin, u32 size, bool write) const noexcept
		{
			return m_range_lock && size && begin >= m_begin && (!write || m_write) &&
				u64(begin) + size <= u64(m_begin) + m_size;
		}
	};

	// Optimization (set cpu_flag::memory)
	bool temporary_unlock(cpu_thread& cpu) noexcept;
	void temporary_unlock() noexcept;

	struct writer_lock final
	{
		atomic_t<u64, 128>* range_lock;

		writer_lock(const writer_lock&) = delete;
		writer_lock& operator=(const writer_lock&) = delete;
		writer_lock() noexcept;
		writer_lock(u32 addr, atomic_t<u64, 128>* range_lock = nullptr, u32 size = 128, u64 flags = range_locked) noexcept;
		~writer_lock() noexcept;
	};
} // namespace vm
