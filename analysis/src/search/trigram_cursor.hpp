// How a trigram posting list is read back (trigram.cpp is the only user): a
// list is kBlock rows per block, each block's first row and byte offset in a
// skip entry, the other rows as varint gaps from the row before.
#ifndef ULSP_ANALYSIS_SRC_SEARCH_TRIGRAM_CURSOR_HPP
#define ULSP_ANALYSIS_SRC_SEARCH_TRIGRAM_CURSOR_HPP

#include "analysis/search/trigram.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace ulsp::analysis::search {

inline constexpr std::uint32_t kBlock = 128;

// Walks one coded list in row order, a decoded block of kBlock rows at a
// time; advance() gallops over the block skips, then searches the block.
class TrigramIndex::Cursor {
public:
    explicit Cursor(const List& list) : list_(list), blocks_((list.count + kBlock - 1) / kBlock) {
        if (blocks_ != 0) {
            load(0);
        }
    }

    bool valid() const noexcept { return at_ < size_; }

    std::uint32_t value() const noexcept { return rows_[at_]; }

    /// The rows of the current block from the cursor on.
    std::span<const std::uint32_t> rest() const noexcept {
        return std::span(rows_).subspan(at_, size_ - at_);
    }

    void next() noexcept {
        if (++at_ == size_) {
            next_block();
        }
    }

    /// To the first row of the following block; invalid after the last one.
    void next_block() noexcept {
        if (block_ + 1 < blocks_) {
            load(block_ + 1);
        } else {
            at_ = size_;
        }
    }

    /// To the first row >= target.
    void advance(std::uint32_t target) noexcept {
        if (!valid() || rows_[at_] >= target) {
            return;
        }
        if (rows_[size_ - 1] < target) {
            // Gallop to the last block that starts at or before the target.
            const Skip* skips = list_.skips;
            std::uint32_t lo = block_ + 1;
            if (lo == blocks_ || skips[lo].first > target) {
                next_block(); // starts past the target, or there is none
                return;
            }
            std::uint32_t step = 1;
            while (lo + step < blocks_ && skips[lo + step].first <= target) {
                lo += step;
                step *= 2;
            }
            const auto* end = skips + std::min(lo + step, blocks_);
            const auto* it =
                std::upper_bound(skips + lo + 1, end, target,
                                 [](std::uint32_t t, const Skip& s) { return t < s.first; });
            load(static_cast<std::uint32_t>(it - skips) - 1);
        }
        // Two lists of like density leapfrog a row or two at a time: look
        // at the next few rows before searching the block.
        const auto few = std::min(at_ + 8, size_);
        while (at_ < few && rows_[at_] < target) {
            ++at_;
        }
        if (at_ == few && at_ < size_ && rows_[at_] < target) {
            at_ = static_cast<std::uint32_t>(
                std::lower_bound(rows_.begin() + at_, rows_.begin() + size_, target) -
                rows_.begin());
        }
        if (at_ == size_) {
            next_block();
        }
    }

private:
    void load(std::uint32_t block) noexcept {
        block_ = block;
        at_ = 0;
        size_ = std::min(kBlock, list_.count - block * kBlock);
        const auto* p = list_.bytes + list_.skips[block].offset;
        std::uint32_t row = list_.skips[block].first;
        rows_[0] = row;
        for (std::uint32_t i = 1; i < size_; ++i) {
            std::uint32_t gap = *p++;
            if (gap >= 0x80U) [[unlikely]] {
                gap &= 0x7fU;
                for (unsigned shift = 7;; shift += 7) {
                    const std::uint32_t byte = *p++;
                    gap |= (byte & 0x7fU) << shift;
                    if (byte < 0x80U) {
                        break;
                    }
                }
            }
            row += gap;
            rows_[i] = row;
        }
    }

    List list_;
    std::uint32_t blocks_ = 0;
    std::uint32_t block_ = 0;
    std::uint32_t at_ = 0;
    std::uint32_t size_ = 0;
    std::array<std::uint32_t, kBlock> rows_;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SRC_SEARCH_TRIGRAM_CURSOR_HPP
