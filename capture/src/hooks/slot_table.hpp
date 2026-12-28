// The vtable slots one layer of hooks has patched, each with the function that was in it before.
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace hooks
{
	// Objects of one interface can have different vtables (a managed and a default-pool texture, or a normal and a
	// multithreaded device), so every slot keeps its own original. A slot is patched once, whatever is put on top of
	// it later. Looking an original up takes no lock, since that happens in every draw.
	class SlotTable
	{
	public:
		// False only when the table is full, and the slot is left alone.
		template <typename T> bool patch(T* slot, T fn)
		{
			std::lock_guard lock(m_mtx);
			Entry* e = find(slot);
			if (!e) return false;
			if (e->slot.load(std::memory_order_relaxed)) return true;
			DWORD old = 0;
			if (!VirtualProtect(slot, sizeof(T), PAGE_EXECUTE_READWRITE, &old)) return false;
			e->original = reinterpret_cast<void*>(*slot);
			e->slot.store(slot, std::memory_order_release);
			*slot = fn;
			VirtualProtect(slot, sizeof(T), old, &old);
			return true;
		}
		// What the slot held before patch(). Null for a slot this table never patched.
		template <typename T> T original(T* slot)
		{
			const Entry* e = find(slot);
			return e && e->slot.load(std::memory_order_acquire) ? reinterpret_cast<T>(e->original) : nullptr;
		}

	private:
		static constexpr uint32_t kBits = 10, kSize = 1u << kBits;
		struct Entry { std::atomic<void*> slot{ nullptr }; void* original = nullptr; };

		// The slot's entry, or the empty one it would get. Entries are never removed.
		Entry* find(void* slot)
		{
			uint32_t at = (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(slot) >> 2) * 0x9e3779b1u) >> (32 - kBits);
			for (uint32_t i = 0; i < kSize; ++i, at = (at + 1) % kSize)
			{
				void* const held = m_entries[at].slot.load(std::memory_order_acquire);
				if (!held || held == slot) return &m_entries[at];
			}
			return nullptr;
		}

		std::mutex m_mtx;
		Entry m_entries[kSize];
	};
}
