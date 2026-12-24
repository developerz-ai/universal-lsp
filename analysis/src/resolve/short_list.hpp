// The rows a large table has under one key, where most keys have one or two: 16 bytes, and the
// first rows in them. A vector is 24, and 32 more for the allocation that holds one row.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_SHORT_LIST_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_SHORT_LIST_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>

namespace ulsp::analysis::resolve {

template <class T>
class ShortList {
    static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_default_constructible_v<T>);
    static_assert(alignof(T) <= alignof(T*));

public:
    /// So many rows need no allocation: those that take no more room than the pointer to one.
    static constexpr std::uint32_t kHere = 8 / sizeof(T);
    static_assert(kHere != 0);

    ShortList() noexcept = default;

    ShortList(const ShortList&) = delete;
    ShortList& operator=(const ShortList&) = delete;

    ShortList(ShortList&& other) noexcept { swap(other); }

    ShortList& operator=(ShortList&& other) noexcept {
        ShortList taken(std::move(other));
        swap(taken);
        return *this;
    }

    ~ShortList() {
        if (capacity_ != kHere) {
            std::allocator<T>().deallocate(rows_.many, capacity_);
        }
    }

    std::span<const T> rows() const noexcept { return {data(), size_}; }

    bool empty() const noexcept { return size_ == 0; }

    /// Puts `row` before the row at `at`.
    void insert(std::size_t at, T row) {
        if (size_ == capacity_) {
            grow();
        }
        T* const rows = data();
        std::copy_backward(rows + at, rows + size_, rows + size_ + 1);
        rows[at] = row;
        ++size_;
    }

    void push_back(T row) { insert(size_, row); }

    void erase(std::size_t at) {
        T* const rows = data();
        std::copy(rows + at + 1, rows + size_, rows + at);
        --size_;
    }

    template <class Pred>
    void erase_if(Pred&& pred) {
        T* const rows = data();
        size_ = static_cast<std::uint32_t>(
            std::remove_if(rows, rows + size_, std::forward<Pred>(pred)) - rows);
    }

private:
    union Rows {
        T* many = nullptr;
        T here[kHere]; // while capacity_ is kHere
    };

    const T* data() const noexcept { return capacity_ == kHere ? rows_.here : rows_.many; }

    T* data() noexcept { return capacity_ == kHere ? rows_.here : rows_.many; }

    void swap(ShortList& other) noexcept {
        std::swap(rows_, other.rows_);
        std::swap(size_, other.size_);
        std::swap(capacity_, other.capacity_);
    }

    /// By half, up to what an allocation of that size has room for: 24, 40, 56 bytes ...
    void grow() {
        const std::size_t bytes = (capacity_ + std::max(capacity_ / 2, 1U)) * sizeof(T);
        const std::size_t room = std::max<std::size_t>((bytes + 7) / 16 * 16 + 8, 24);
        const auto capacity = static_cast<std::uint32_t>(room / sizeof(T));
        T* const rows = std::allocator<T>().allocate(capacity);
        std::copy_n(data(), size_, rows);
        if (capacity_ != kHere) {
            std::allocator<T>().deallocate(rows_.many, capacity_);
        }
        rows_.many = rows;
        capacity_ = capacity;
    }

    Rows rows_;
    std::uint32_t size_ = 0;
    std::uint32_t capacity_ = kHere;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_SHORT_LIST_HPP
