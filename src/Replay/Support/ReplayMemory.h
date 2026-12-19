#pragma once

#include <cstddef>
#include <cstring>

#include "src/Platform/ReadableMemory.h"

namespace ReplayMemory {
    // While alive, IsReadable on this thread remembers validated regions. Open
    // one only around synchronous reads that cannot free engine memory; nested
    // scopes share the outermost cache.
    class RegionScope {
    public:
        RegionScope() noexcept;
        ~RegionScope();
        RegionScope(const RegionScope&) = delete;
        RegionScope& operator=(const RegionScope&) = delete;

    private:
        ReadableMemory::RegionCache cache_;
        bool owner_ = false;
    };

    bool IsReadable(const void* address, std::size_t size) noexcept;

    bool IsExecutable(const void* address) noexcept;

    template<typename T>
    T* FieldAt(void* base, const std::ptrdiff_t offset) noexcept {
        return reinterpret_cast<T*>(static_cast<std::byte*>(base) + offset);
    }

    template<typename T>
    const T* FieldAt(const void* base, const std::ptrdiff_t offset) noexcept {
        return reinterpret_cast<const T*>(static_cast<const std::byte*>(base) + offset);
    }

    template<typename T>
    bool HasField(const void* base, const std::ptrdiff_t offset) noexcept {
        return base && IsReadable(static_cast<const std::byte*>(base) + offset, sizeof(T));
    }

    template<typename T>
    bool HasBytesThrough(const void* base, const std::ptrdiff_t offset) noexcept {
        return base && IsReadable(base, static_cast<std::size_t>(offset) + sizeof(T));
    }

    template<typename T>
    bool ReadField(const void* base, const std::ptrdiff_t offset, T* out) noexcept {
        if (!out || !HasField<T>(base, offset)) return false;
        std::memcpy(out, static_cast<const std::byte*>(base) + offset, sizeof(T));
        return true;
    }
} // namespace ReplayMemory
