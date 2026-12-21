// The program's operator new and delete: malloc and free, counted. Every form
// is replaced, so that none pairs with a sanitizer's own (which would report a
// mismatch for memory from malloc freed by its operator delete).
#include "allocations.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): operator new counts into it
std::atomic<std::uint64_t> g_bytes{0};

void* allocate(std::size_t size) {
    g_bytes.fetch_add(size, std::memory_order_relaxed);
    void* p = std::malloc(size == 0 ? 1 : size); // NOLINT(cppcoreguidelines-no-malloc)
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;
}

void* allocate(std::size_t size, std::align_val_t align) {
    g_bytes.fetch_add(size, std::memory_order_relaxed);
    const auto alignment = static_cast<std::size_t>(align);
    const std::size_t rounded = (size + alignment - 1) / alignment * alignment;
    void* p = std::aligned_alloc(alignment, rounded == 0 ? alignment : rounded);
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;
}

void release(void* p) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}

} // namespace

namespace ulsp::analysis::test {

std::uint64_t allocated_bytes() noexcept {
    return g_bytes.load(std::memory_order_relaxed);
}

void reset_allocated_bytes() noexcept {
    g_bytes.store(0, std::memory_order_relaxed);
}

} // namespace ulsp::analysis::test

void* operator new(std::size_t size) {
    return allocate(size);
}

void* operator new[](std::size_t size) {
    return allocate(size);
}

void* operator new(std::size_t size, std::align_val_t align) {
    return allocate(size, align);
}

void* operator new[](std::size_t size, std::align_val_t align) {
    return allocate(size, align);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return allocate(size);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return allocate(size);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    try {
        return allocate(size, align);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    try {
        return allocate(size, align);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void operator delete(void* p) noexcept {
    release(p);
}

void operator delete[](void* p) noexcept {
    release(p);
}

void operator delete(void* p, std::size_t) noexcept {
    release(p);
}

void operator delete[](void* p, std::size_t) noexcept {
    release(p);
}

void operator delete(void* p, std::align_val_t) noexcept {
    release(p);
}

void operator delete[](void* p, std::align_val_t) noexcept {
    release(p);
}

void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    release(p);
}

void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    release(p);
}

void operator delete(void* p, const std::nothrow_t&) noexcept {
    release(p);
}

void operator delete[](void* p, const std::nothrow_t&) noexcept {
    release(p);
}

void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept {
    release(p);
}

void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept {
    release(p);
}
