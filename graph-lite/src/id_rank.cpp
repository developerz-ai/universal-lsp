#include "id_rank.hpp"

#include "grow.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>

namespace graph_lite::internal {
namespace {

// The direct table stays while it costs at most ~128 bytes per real block
// (32 u32 entries) plus a fixed 4 KiB — the same order as the blocks it
// indexes. Past that, ids are sparse and binary search is the cheaper answer.
bool direct_fits(uint64_t span_blocks, uint64_t blocks) noexcept {
    return span_blocks <= 32 * blocks + 1024;
}

// End of the run of consecutive ids starting at `begin`: one compare per id.
size_t run_end(std::span<const uint64_t> ids, size_t begin) noexcept {
    size_t end = begin + 1;
    while (end < ids.size() && ids[end] == ids[end - 1] + 1)
        ++end;
    assert((end == ids.size() || ids[end] > ids[end - 1]) && "ids must be strictly ascending");
    return end;
}

// Sets bits [from, to] (inclusive) of a 1024-bit block, a word at a time.
void set_bits(uint64_t* block, uint64_t from, uint64_t to) noexcept {
    for (uint64_t word = from / 64; word <= to / 64; ++word) {
        const uint64_t low = word == from / 64 ? from % 64 : 0;
        const uint64_t high = word == to / 64 ? to % 64 : 63;
        block[word] |= (~uint64_t{0} >> (63 - high)) & (~uint64_t{0} << low);
    }
}

} // namespace

// Runs of consecutive ids — most of any id space a store issues — set whole
// words at once, so a dense range costs a compare per id and a store per word.
IdRank IdRank::build(std::span<const uint64_t> ascending_ids) {
    IdRank rank;
    if (ascending_ids.empty())
        return rank;
    // Every block a run touches holds one of its ids; a block shared by two
    // runs is counted once.
    size_t blocks = 0;
    uint64_t counted = UINT64_MAX; // last block counted; no block number is this
    for (size_t begin = 0, end = 0; begin < ascending_ids.size(); begin = end) {
        end = run_end(ascending_ids, begin);
        const uint64_t first = ascending_ids[begin] / kBlockBits;
        const uint64_t last = ascending_ids[end - 1] / kBlockBits;
        blocks += static_cast<size_t>(last - first + 1) - (first == counted ? 1 : 0);
        counted = last;
    }
    rank.numbers_.reserve(blocks);
    rank.ranks_.reserve(blocks);
    rank.words_.assign(blocks * kWordsPerBlock, 0);
    for (size_t begin = 0, end = 0; begin < ascending_ids.size(); begin = end) {
        end = run_end(ascending_ids, begin);
        const uint64_t low = ascending_ids[begin];
        const uint64_t high = ascending_ids[end - 1];
        for (uint64_t number = low / kBlockBits; number <= high / kBlockBits; ++number) {
            const uint64_t from = std::max(low, number * kBlockBits);
            const uint64_t to = std::min(high, number * kBlockBits + (kBlockBits - 1));
            if (rank.numbers_.empty() || rank.numbers_.back() != number) {
                rank.numbers_.push_back(number);
                rank.ranks_.push_back(static_cast<uint32_t>(begin + (from - low)));
            }
            set_bits(rank.words_.data() + (rank.numbers_.size() - 1) * kWordsPerBlock,
                     from % kBlockBits, to % kBlockBits);
        }
    }
    rank.sub_.assign(rank.words_.size(), 0);
    for (size_t w = 0; w < rank.words_.size(); ++w)
        if (w % kWordsPerBlock != 0)
            rank.sub_[w] =
                static_cast<uint16_t>(rank.sub_[w - 1] + std::popcount(rank.words_[w - 1]));
    rank.slotted_ = static_cast<uint32_t>(ascending_ids.size());
    const uint64_t span = rank.numbers_.back() + 1;
    rank.direct_ = direct_fits(span, blocks);
    if (rank.direct_) {
        rank.table_.assign(static_cast<size_t>(span), kNoIndex);
        for (size_t b = 0; b < blocks; ++b)
            rank.table_[static_cast<size_t>(rank.numbers_[b])] = static_cast<uint32_t>(b);
    }
    return rank;
}

uint32_t IdRank::find_block(uint64_t number) const noexcept {
    if (direct_)
        return number < table_.size() ? table_[static_cast<size_t>(number)] : kNoIndex;
    const auto it = std::lower_bound(numbers_.begin(), numbers_.end(), number);
    if (it == numbers_.end() || *it != number)
        return kNoIndex;
    return static_cast<uint32_t>(it - numbers_.begin());
}

uint32_t IdRank::lookup(uint64_t id) const noexcept {
    const uint32_t block = find_block(id / kBlockBits);
    if (block == kNoIndex)
        return kNoIndex;
    const size_t word =
        static_cast<size_t>(block) * kWordsPerBlock + static_cast<size_t>((id % kBlockBits) / 64);
    const uint64_t bit = uint64_t{1} << (id % 64);
    if ((words_[word] & bit) == 0)
        return kNoIndex;
    return ranks_[block] + sub_[word] +
           static_cast<uint32_t>(std::popcount(words_[word] & (bit - 1)));
}

void IdRank::drop_trailing_empty_blocks() noexcept {
    // Only an abandoned prepare leaves an empty block, and only at the end.
    while (!numbers_.empty() && ranks_.back() == slotted_) {
        const auto* first = words_.data() + words_.size() - kWordsPerBlock;
        if (std::any_of(first, first + kWordsPerBlock, [](uint64_t w) { return w != 0; }))
            break;
        if (direct_ && numbers_.back() < table_.size())
            table_[static_cast<size_t>(numbers_.back())] = kNoIndex;
        numbers_.pop_back();
        ranks_.pop_back();
        words_.resize(words_.size() - kWordsPerBlock);
        sub_.resize(sub_.size() - kWordsPerBlock);
    }
}

void IdRank::prepare(uint64_t id) {
    drop_trailing_empty_blocks();
    const uint64_t number = id / kBlockBits;
    if (!numbers_.empty() && numbers_.back() == number)
        return;
    assert((numbers_.empty() || numbers_.back() < number) && "ids must ascend");
    const size_t blocks = numbers_.size() + 1;
    const bool stay_direct = direct_ && direct_fits(number + 1, blocks);
    reserve_for(numbers_, blocks);
    reserve_for(ranks_, blocks);
    reserve_for(words_, blocks * kWordsPerBlock);
    reserve_for(sub_, blocks * kWordsPerBlock);
    if (stay_direct)
        reserve_for(table_, static_cast<size_t>(number) + 1);
    // Everything is reserved; nothing below can throw.
    if (direct_ && !stay_direct) {
        std::vector<uint32_t>().swap(table_);
        direct_ = false;
    }
    if (direct_) {
        table_.resize(static_cast<size_t>(number) + 1, kNoIndex);
        table_[static_cast<size_t>(number)] = static_cast<uint32_t>(numbers_.size());
    }
    numbers_.push_back(number);
    ranks_.push_back(slotted_);
    words_.resize(blocks * kWordsPerBlock, 0);
    sub_.resize(blocks * kWordsPerBlock, 0);
}

void IdRank::commit(uint64_t id) noexcept {
    assert(!numbers_.empty() && numbers_.back() == id / kBlockBits && "commit without prepare");
    const size_t first = words_.size() - kWordsPerBlock;
    const size_t word = first + static_cast<size_t>((id % kBlockBits) / 64);
    words_[word] |= uint64_t{1} << (id % 64);
    for (size_t later = word + 1; later < words_.size(); ++later)
        ++sub_[later]; // the words after it in this block now count it
    ++slotted_;
}

void IdRank::reserve_appends(std::span<const uint64_t> ids) {
    // Consecutive ids, the usual batch, name a block once a thousand: what is
    // sorted is about the blocks, not the ids.
    std::vector<uint64_t> numbers;
    for (const uint64_t id : ids)
        if (const uint64_t number = id / kBlockBits; numbers.empty() || numbers.back() != number)
            numbers.push_back(number);
    std::sort(numbers.begin(), numbers.end());
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
    if (numbers.empty())
        return;
    const size_t blocks = numbers_.size() + numbers.size();
    reserve_for(numbers_, blocks);
    reserve_for(ranks_, blocks);
    reserve_for(words_, blocks * kWordsPerBlock);
    reserve_for(sub_, blocks * kWordsPerBlock);
    // The table only up to the last block prepare() will keep direct: replay
    // its decision over the new blocks in the ascending order it sees them.
    // One far id turns the rank sparse; reserving for that id would ask for a
    // table spanning the id space.
    uint64_t span = 0;
    size_t count = numbers_.size();
    for (const uint64_t number : numbers) {
        if (!numbers_.empty() && number <= numbers_.back())
            continue; // an existing block: nothing new to index
        if (!direct_ || !direct_fits(number + 1, ++count))
            break;
        span = number + 1;
    }
    if (span > 0)
        reserve_for(table_, static_cast<size_t>(span));
}

uint64_t IdRank::memory_bytes() const noexcept {
    return static_cast<uint64_t>(numbers_.capacity()) * sizeof(uint64_t) +
           static_cast<uint64_t>(ranks_.capacity()) * sizeof(uint32_t) +
           static_cast<uint64_t>(words_.capacity()) * sizeof(uint64_t) +
           static_cast<uint64_t>(sub_.capacity()) * sizeof(uint16_t) +
           static_cast<uint64_t>(table_.capacity()) * sizeof(uint32_t);
}

LiveBits LiveBits::all_set(uint32_t count) {
    LiveBits bits;
    bits.words_.assign((static_cast<size_t>(count) + 63) / 64, ~uint64_t{0});
    if (count % 64 != 0)
        bits.words_.back() = (uint64_t{1} << (count % 64)) - 1;
    bits.size_ = count;
    return bits;
}

void LiveBits::prepare() {
    const size_t words = static_cast<size_t>(size_) / 64 + 1;
    if (words <= words_.size())
        return;
    reserve_for(words_, words);
    words_.resize(words, 0);
}

void LiveBits::reserve(uint32_t extra) {
    const size_t words = (static_cast<size_t>(size_) + extra) / 64 + 1;
    if (words <= words_.size())
        return;
    reserve_for(words_, words);
    words_.resize(words, 0);
}

void LiveBits::push_prepared() noexcept {
    assert(size_ / 64 < words_.size() && "push_prepared without prepare");
    words_[size_ / 64] |= uint64_t{1} << (size_ % 64);
    ++size_;
}

} // namespace graph_lite::internal
