#include "analysis/search/prefix.hpp"

#include "analysis/search/query_parse.hpp"

#include <algorithm>

namespace ulsp::analysis::search {

void PrefixIndex::add(std::uint32_t row, std::string_view name) {
    const auto norm = normalize(name);
    entries_.push_back(
        {static_cast<std::uint32_t>(buffer_.size()), static_cast<std::uint32_t>(norm.size()), row});
    buffer_ += norm;
}

// Saved front-coded: entries are sorted by key, so each key is the length it
// shares with the previous one plus the rest. Loaded, rows that share a key
// share its bytes.
void PrefixIndex::save(BytesOut& out) const {
    out.varint(entries_.size());
    std::string_view previous;
    for (const auto& e : entries_) {
        const auto k = key(e);
        const auto shared =
            static_cast<std::size_t>(std::ranges::mismatch(k, previous).in1 - k.begin());
        out.varint(shared);
        out.str(k.substr(shared));
        out.varint(e.row);
        previous = k;
    }
}

void PrefixIndex::load(BytesIn& in, std::size_t table_rows) {
    buffer_.clear();
    entries_.clear();
    const auto n = in.count(3);
    if (n > table_rows) {
        in.fail("more prefix entries than rows in the symbol table");
    }
    Entry previous{};
    for (std::uint64_t i = 0; i < n; ++i) {
        const auto shared = in.varint();
        if (shared > previous.length) {
            in.fail("a prefix key shares " + std::to_string(shared) + " bytes with a key of " +
                    std::to_string(previous.length));
        }
        const auto rest = in.str();
        const auto row = in.varint();
        // The shared bytes are equal: only what follows them can be out of order.
        if (row >= table_rows || row > 0xffffffffU || rest < key(previous).substr(shared)) {
            in.fail("prefix entry " + std::to_string(i) + " is out of order or does not fit");
        }
        const auto length = shared + rest.size();
        Entry entry{previous.offset, previous.length, static_cast<std::uint32_t>(row)};
        if (i == 0 || rest != key(previous).substr(shared)) { // another key than the previous one
            if (buffer_.size() + length > 0xffffffffU) {
                in.fail("prefix index exceeds the 32-bit string buffer");
            }
            entry.offset = static_cast<std::uint32_t>(buffer_.size());
            entry.length = static_cast<std::uint32_t>(length);
            buffer_.append(buffer_, previous.offset, shared);
            buffer_ += rest;
        }
        entries_.push_back(entry);
        previous = entry;
    }
}

// Sorted on the key's first eight bytes as one big-endian integer, the bytes
// themselves only between keys that share them: most comparisons never leave
// the array being sorted. Then rows that share a key share its bytes, as in a
// loaded index.
void PrefixIndex::finish() {
    struct Keyed {
        std::uint64_t head = 0;
        Entry entry;
    };

    std::vector<Keyed> keyed;
    keyed.reserve(entries_.size());
    for (const auto& e : entries_) {
        std::uint64_t head = 0;
        const auto k = key(e);
        for (std::size_t i = 0; i < 8; ++i) {
            head = (head << 8U) | (i < k.size() ? static_cast<std::uint8_t>(k[i]) : 0U);
        }
        keyed.push_back({head, e});
    }
    std::ranges::sort(keyed, [this](const Keyed& a, const Keyed& b) {
        if (a.head != b.head) {
            return a.head < b.head;
        }
        const auto ka = key(a.entry);
        const auto kb = key(b.entry);
        return ka != kb ? ka < kb : a.entry.row < b.entry.row;
    });
    std::string buffer;
    std::string_view previous;
    for (std::size_t i = 0; i < keyed.size(); ++i) {
        const auto k = key(keyed[i].entry);
        if (i == 0 || k != previous) {
            buffer += k;
        }
        previous = k;
        entries_[i] = {static_cast<std::uint32_t>(buffer.size() - k.size()),
                       static_cast<std::uint32_t>(k.size()), keyed[i].entry.row};
    }
    buffer.shrink_to_fit();
    buffer_ = std::move(buffer);
}

std::vector<std::uint32_t> PrefixIndex::exact(std::string_view name) const {
    const auto norm = normalize(name);
    auto lo = std::ranges::lower_bound(entries_, std::string_view(norm), {},
                                       [this](const Entry& e) { return key(e); });
    std::vector<std::uint32_t> out;
    for (; lo != entries_.end() && key(*lo) == norm; ++lo) {
        out.push_back(lo->row);
    }
    return out;
}

std::vector<std::uint32_t> PrefixIndex::prefix(std::string_view prefix, std::size_t limit) const {
    const auto norm = normalize(prefix);
    if (norm.empty()) {
        return {};
    }
    auto it = std::ranges::lower_bound(entries_, std::string_view(norm), {},
                                       [this](const Entry& e) { return key(e); });
    std::vector<Entry> found;
    // Collect a bounded window, then prefer the shortest completions.
    for (; it != entries_.end() && key(*it).starts_with(norm) && found.size() < limit * 4; ++it) {
        found.push_back(*it);
    }
    std::ranges::stable_sort(found, {}, [](const Entry& e) { return e.length; });
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < found.size() && out.size() < limit; ++i) {
        out.push_back(found[i].row);
    }
    return out;
}

} // namespace ulsp::analysis::search
