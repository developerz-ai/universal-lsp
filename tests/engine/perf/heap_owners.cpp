#include "heap_owners.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

/// Before every block: who allocated it, and how much.
struct alignas(std::max_align_t) Header {
    std::uint64_t bytes;
    std::uint32_t owner;
};

/// Threads get a number at their first allocation; the ones past the end share the last.
constexpr std::uint32_t max_threads = 256;

std::array<std::atomic<std::int64_t>, max_threads> g_uncollected{};
std::array<std::atomic<bool>, max_threads> g_exited{};
std::atomic<std::uint32_t> g_threads{0};

std::uint32_t this_thread() noexcept {
    thread_local const std::uint32_t id =
        std::min(g_threads.fetch_add(1, std::memory_order_relaxed), max_threads - 1);
    return id;
}

/// A thread that ended holds nothing: mimalloc gives its heap up for others to take.
struct Exit {
    explicit Exit(std::uint32_t thread) noexcept : id(thread) {}

    ~Exit() {
        g_exited.at(id).store(true);
        g_uncollected.at(id).store(0);
    }

    Exit(const Exit&) = delete;
    Exit& operator=(const Exit&) = delete;
    Exit(Exit&&) = delete;
    Exit& operator=(Exit&&) = delete;

    std::uint32_t id;
};

void* owned(std::size_t n) noexcept {
    thread_local const Exit at_exit(this_thread());
    auto* header = static_cast<Header*>(std::malloc(sizeof(Header) + n));
    if (header == nullptr) {
        return nullptr;
    }
    *header = {n, this_thread()};
    return header + 1;
}

void* owned_or_throw(std::size_t n) {
    if (void* p = owned(n)) {
        return p;
    }
    throw std::bad_alloc();
}

void release(void* p) noexcept {
    if (p == nullptr) {
        return;
    }
    Header* header = static_cast<Header*>(p) - 1;
    if (header->owner != this_thread() && !g_exited.at(header->owner).load()) {
        g_uncollected.at(header->owner)
            .fetch_add(static_cast<std::int64_t>(header->bytes), std::memory_order_relaxed);
    }
    std::free(header);
}

} // namespace

namespace ulsp::perf {

std::int64_t uncollected_bytes() noexcept {
    std::int64_t held = 0;
    for (std::uint32_t id = 0; id < max_threads; ++id) {
        held += id == this_thread() ? 0 : g_uncollected.at(id).load(std::memory_order_relaxed);
    }
    return held;
}

} // namespace ulsp::perf

// The definition engine/src/core/heap.cpp looks for, null in every other test.
extern "C" void mi_collect(bool /*force*/) noexcept {
    g_uncollected.at(this_thread()).store(0, std::memory_order_relaxed);
}

void* operator new(std::size_t n) {
    return owned_or_throw(n);
}

void* operator new[](std::size_t n) {
    return owned_or_throw(n);
}

// The nothrow forms too: a partial override pairs our deletes with someone else's news.
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    return owned(n);
}

void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    return owned(n);
}

void operator delete(void* p, const std::nothrow_t&) noexcept {
    release(p);
}

void operator delete[](void* p, const std::nothrow_t&) noexcept {
    release(p);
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
