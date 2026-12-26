// The bytes of one string value, shared by every string pool that holds it. A
// snapshot copies its source's pool, and a value may be megabytes: the copy
// names the same bytes instead. They are written once, before anyone else can
// see them, so any number of threads may read them; the last holder frees them,
// whichever thread that is on.
#ifndef GRAPH_LITE_SHARED_TEXT_HPP
#define GRAPH_LITE_SHARED_TEXT_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string_view>
#include <utility>

namespace graph_lite::internal {

class SharedText {
public:
    // Holds nothing: get() is null.
    SharedText() noexcept = default;

    // A copy of `text`, NUL-terminated. Throws std::bad_alloc.
    explicit SharedText(std::string_view text) {
        void* const memory = ::operator new(bytes_for(text.size()));
        block_ = ::new (memory) Block{};
        char* const bytes = reinterpret_cast<char*>(block_ + 1);
        std::memcpy(bytes, text.data(), text.size());
        bytes[text.size()] = '\0';
    }

    ~SharedText() {
        if (block_ == nullptr || block_->holders.fetch_sub(1, std::memory_order_acq_rel) != 1)
            return;
        block_->~Block();
        ::operator delete(block_);
    }

    SharedText(const SharedText& other) noexcept : block_(other.block_) {
        if (block_ != nullptr)
            block_->holders.fetch_add(1, std::memory_order_relaxed);
    }

    SharedText(SharedText&& other) noexcept : block_(std::exchange(other.block_, nullptr)) {}

    SharedText& operator=(SharedText other) noexcept {
        std::swap(block_, other.block_);
        return *this;
    }

    [[nodiscard]] const char* get() const noexcept {
        return block_ == nullptr ? nullptr : reinterpret_cast<const char*>(block_ + 1);
    }

    // What a text of `length` bytes allocates.
    [[nodiscard]] static constexpr size_t bytes_for(size_t length) noexcept {
        return sizeof(Block) + length + 1;
    }

private:
    // The text follows it in the same allocation. Four bytes, for short texts:
    // eight would push many of them into the allocator's next size. The count
    // cannot wrap: that takes 2^32 pools alive at once, each a snapshot's.
    struct Block {
        std::atomic<uint32_t> holders{1};
    };

    Block* block_ = nullptr;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_SHARED_TEXT_HPP
