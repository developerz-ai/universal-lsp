// The allocator override behind the alloc-failure sweeps: a countdown scope,
// a tally scope that sums the bytes requested inside it, and a ceiling scope
// that refuses any one request above a size.
// The first threshold-1 allocations inside the scope go through; every
// allocation after that throws bad_alloc until the scope ends. Defining the
// global operator new/delete here keeps the override to the single test binary
// that includes it — the same pattern model_properties_test.cpp uses for its
// own operator new. Kept in a header, not the test file, so the sweep file
// stays inside the 500-line guard.
#ifndef GRAPH_LITE_TESTS_ALLOC_PROBE_HPP
#define GRAPH_LITE_TESTS_ALLOC_PROBE_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>

#ifdef _MSVC_STL_VERSION
static_assert(_ITERATOR_DEBUG_LEVEL == 0,
              "graph-lite allocation probes require the release STL ABI");
#endif

#ifdef _WIN32
#include <malloc.h>
#endif

namespace graph_lite_test {

class AllocProbe {
public:
    class Scope {
    public:
        // `once`: that allocation alone, the ones after it go through again.
        explicit Scope(int refuse_at, bool once = false) {
            countdown().store(refuse_at, std::memory_order_relaxed);
            single().store(once, std::memory_order_relaxed);
            active().store(true, std::memory_order_relaxed);
        }

        ~Scope() { active().store(false, std::memory_order_relaxed); }

        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };

    // Counts the bytes every allocation inside the scope asks for.
    class Tally {
    public:
        Tally() {
            bytes().store(0, std::memory_order_relaxed);
            counting().store(true, std::memory_order_relaxed);
        }

        ~Tally() { counting().store(false, std::memory_order_relaxed); }

        Tally(const Tally&) = delete;
        Tally& operator=(const Tally&) = delete;

        [[nodiscard]] std::size_t total() const { return bytes().load(std::memory_order_relaxed); }
    };

    // More than any supported standard allocator adds to the block it was asked
    // for. Microsoft's adds the most: from 4096 bytes on it realigns a block
    // itself, which costs a pointer, a debug sentinel and 31 bytes, 47 in all
    // (_Non_user_size in <xmemory>). The others add nothing.
    static constexpr std::size_t kBlockOverhead = 64;

    // Refuses every single allocation for more than `limit` bytes of elements:
    // one within kBlockOverhead above it may be the allocator's own, and passes.
    class Ceiling {
    public:
        explicit Ceiling(std::size_t limit) {
            largest().store(limit + kBlockOverhead, std::memory_order_relaxed);
        }

        ~Ceiling() { largest().store(SIZE_MAX, std::memory_order_relaxed); }

        Ceiling(const Ceiling&) = delete;
        Ceiling& operator=(const Ceiling&) = delete;
    };

    static bool refuse_next(std::size_t size) {
        if (size > largest().load(std::memory_order_relaxed))
            return true;
        if (counting().load(std::memory_order_relaxed))
            bytes().fetch_add(size, std::memory_order_relaxed);
        if (!active().load(std::memory_order_relaxed))
            return false;
        const int left = countdown().fetch_sub(1, std::memory_order_relaxed);
        return single().load(std::memory_order_relaxed) ? left == 1 : left <= 1;
    }

    // Allocations made and not yet freed, by everyone in the process.
    static int64_t live() { return held().load(std::memory_order_relaxed); }

    static void count(int64_t change) { held().fetch_add(change, std::memory_order_relaxed); }

private:
    AllocProbe() = default;

    static std::atomic<bool>& active() {
        static std::atomic<bool> state{false};
        return state;
    }

    static std::atomic<bool>& counting() {
        static std::atomic<bool> state{false};
        return state;
    }

    static std::atomic<std::size_t>& bytes() {
        static std::atomic<std::size_t> value{0};
        return value;
    }

    static std::atomic<std::size_t>& largest() {
        static std::atomic<std::size_t> value{SIZE_MAX};
        return value;
    }

    static std::atomic<bool>& single() {
        static std::atomic<bool> state{false};
        return state;
    }

    static std::atomic<int64_t>& held() {
        static std::atomic<int64_t> value{0};
        return value;
    }

    static std::atomic<int>& countdown() {
        static std::atomic<int> value{0};
        return value;
    }
};

} // namespace graph_lite_test

void* operator new(std::size_t size) {
    if (graph_lite_test::AllocProbe::refuse_next(size))
        throw std::bad_alloc();
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        graph_lite_test::AllocProbe::count(1);
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    return ::operator new(size == 0 ? 1 : size);
}

// The nothrow forms route through the throwing ones so every allocation in the
// binary — gtest's temporary buffers included — passes the same probe and lands
// in the same malloc/free pair; a partial override pairs our deletes with
// someone else's news, which ASan reports as alloc-dealloc-mismatch.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return ::operator new(size == 0 ? 1 : size);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return ::operator new[](size == 0 ? 1 : size);
    } catch (...) {
        return nullptr;
    }
}

void operator delete(void* p) noexcept {
    if (p != nullptr)
        graph_lite_test::AllocProbe::count(-1);
    std::free(p);
}

void operator delete[](void* p) noexcept {
    ::operator delete(p);
}

void operator delete(void* p, std::size_t) noexcept {
    ::operator delete(p);
}

void operator delete[](void* p, std::size_t) noexcept {
    ::operator delete(p);
}

// Placement deallocation counterparts of the nothrow forms; the compiler calls
// them to clean up a failed constructor after a nothrow new.
void operator delete(void* p, const std::nothrow_t&) noexcept {
    ::operator delete(p);
}

void operator delete[](void* p, const std::nothrow_t&) noexcept {
    ::operator delete(p);
}

void* operator new(std::size_t size, std::align_val_t align) {
    if (graph_lite_test::AllocProbe::refuse_next(size)) {
        throw std::bad_alloc();
    }
    const auto alignment = static_cast<std::size_t>(align);
#ifdef _WIN32
    void* p = _aligned_malloc(size == 0 ? 1 : size, alignment);
#else
    if (size > std::numeric_limits<std::size_t>::max() - (alignment - 1)) {
        throw std::bad_alloc();
    }
    const auto rounded = size == 0 ? alignment : (size + alignment - 1) & ~(alignment - 1);
    void* p = std::aligned_alloc(alignment, rounded);
#endif
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    graph_lite_test::AllocProbe::count(1);
    return p;
}

void* operator new[](std::size_t size, std::align_val_t align) {
    return ::operator new(size, align);
}

void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    try {
        return ::operator new(size, align);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t& tag) noexcept {
    return ::operator new(size, align, tag);
}

void operator delete(void* p, std::align_val_t) noexcept {
    if (p != nullptr)
        graph_lite_test::AllocProbe::count(-1);
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}

void operator delete[](void* p, std::align_val_t align) noexcept {
    ::operator delete(p, align);
}

void operator delete(void* p, std::size_t, std::align_val_t align) noexcept {
    ::operator delete(p, align);
}

void operator delete[](void* p, std::size_t, std::align_val_t align) noexcept {
    ::operator delete(p, align);
}

void operator delete(void* p, std::align_val_t align, const std::nothrow_t&) noexcept {
    ::operator delete(p, align);
}

void operator delete[](void* p, std::align_val_t align, const std::nothrow_t&) noexcept {
    ::operator delete(p, align);
}

#endif // GRAPH_LITE_TESTS_ALLOC_PROBE_HPP
