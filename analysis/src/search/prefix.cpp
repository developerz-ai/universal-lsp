#include "analysis/search/prefix.hpp"

#include "analysis/search/query_parse.hpp"

#include <algorithm>
#include <iterator>
#include <span>

namespace ulsp::analysis::search {
namespace {

/// The optimal string alignment distance (Levenshtein's plus the swap of two neighbours)
/// between the beginnings of a key and all of one name, a row per character of the key.
class Edits {
public:
    Edits(std::string_view name, std::size_t longest_key)
        : name_(name), rows_((longest_key + 1) * (name.size() + 1)) {
        for (std::size_t j = 0; j <= name.size(); ++j) {
            rows_[j] = j;
        }
    }

    /// Fills the row of key[0, length); those of shorter beginnings are of this key.
    /// Returns the least in it: no key that begins so is closer.
    std::size_t extend(std::string_view key, std::size_t length) {
        const auto row = at(length);
        const auto above = at(length - 1);
        const char c = key[length - 1];
        row[0] = length;
        std::size_t least = length;
        for (std::size_t j = 1; j <= name_.size(); ++j) {
            const std::size_t change = c == name_[j - 1] ? 0 : 1;
            row[j] = std::min({above[j] + 1, row[j - 1] + 1, above[j - 1] + change});
            if (length > 1 && j > 1 && c == name_[j - 2] && key[length - 2] == name_[j - 1]) {
                row[j] = std::min(row[j], at(length - 2)[j - 2] + 1);
            }
            least = std::min(least, row[j]);
        }
        return least;
    }

    std::size_t of(std::size_t length) { return at(length).back(); }

private:
    std::span<std::size_t> at(std::size_t length) {
        const std::size_t width = name_.size() + 1;
        return std::span(rows_).subspan(length * width, width);
    }

    std::string_view name_;
    std::vector<std::size_t> rows_;
};

} // namespace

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

void PrefixIndex::near_names(
    std::string_view name, std::size_t edits,
    const std::function<void(std::uint32_t row, std::size_t edits)>& found) const {
    constexpr std::size_t longest = 128;
    const auto want = normalize(name);
    if (want.empty() || want.size() > longest) {
        return;
    }
    Edits distance(want, want.size() + edits + 1); // one longer is too far whatever it holds
    std::string_view previous; // the rows [0, known] of `distance` are of its beginnings
    std::size_t known = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
        const auto k = key(*it);
        const auto shared = std::ranges::mismatch(k, previous.substr(0, known)).in1 - k.begin();
        known = static_cast<std::size_t>(shared);
        previous = k;
        bool close = true;
        while (close && known < k.size()) {
            ++known;
            close = distance.extend(k, known) <= edits;
        }
        if (close) {
            if (const auto d = distance.of(known); d <= edits) {
                found(it->row, d);
            }
            ++it;
            continue;
        }
        // Past every key that begins so: near by as a rule, so doubling steps before halving.
        const auto begins_so = [&](const Entry& e) {
            return key(e).starts_with(k.substr(0, known));
        };
        std::ptrdiff_t step = 1;
        while (step < std::distance(it, entries_.end()) && begins_so(*std::next(it, step))) {
            step *= 2;
        }
        const auto last = std::next(it, std::min(step, std::distance(it, entries_.end())));
        it = std::partition_point(std::next(it, step / 2), last, begins_so);
    }
}

} // namespace ulsp::analysis::search
