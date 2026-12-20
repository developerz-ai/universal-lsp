// Names that hold within a span of a file, and which of them hold at one place.
// Spans nest or lie apart, as scopes do, so asking costs the depth of the nesting,
// however many functions of the file declare the same name.
#ifndef ULSP_ANALYSIS_SUPPORT_SCOPED_ROWS_HPP
#define ULSP_ANALYSIS_SUPPORT_SCOPED_ROWS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <tuple>
#include <vector>

namespace ulsp::analysis {

template <class Key>
class ScopedRows {
public:
    struct Entry {
        Key key;
        std::uint32_t begin;
        std::uint32_t end; // kOpen: the end of the file
        std::uint32_t row;
        std::uint32_t outer = kOpen; // the entry of the same key around this one
    };

    static constexpr std::uint32_t kOpen = std::numeric_limits<std::uint32_t>::max();

    void add(Key key, std::uint32_t begin, std::uint32_t end, std::uint32_t row) {
        entries_.push_back({key, begin, end, row});
    }

    /// To call once, after the last add().
    void index() {
        std::ranges::stable_sort(entries_, [](const Entry& a, const Entry& b) {
            return std::tie(a.key, a.begin, b.end) < std::tie(b.key, b.begin, a.end);
        });
        for (std::uint32_t i = 1; i < entries_.size(); ++i) {
            auto outer = i - 1;
            while (outer != kOpen && entries_[outer].key == entries_[i].key &&
                   !holds(entries_[outer], entries_[i].begin)) {
                outer = entries_[outer].outer;
            }
            entries_[i].outer =
                outer != kOpen && entries_[outer].key == entries_[i].key ? outer : kOpen;
        }
    }

    /// Calls `fn(entry)` for the entries of `key` around byte `at`, the innermost
    /// first, while it returns true. Returns how many entries it looked at.
    template <class Fn>
    std::size_t around(const Key& key, std::uint32_t at, const Fn& fn) const {
        const auto after =
            std::ranges::upper_bound(entries_, std::tie(key, at), {},
                                     [](const Entry& e) { return std::tie(e.key, e.begin); });
        auto i = static_cast<std::uint32_t>(after - entries_.begin()) - 1; // none: kOpen
        std::size_t looked = 0;
        for (; i != kOpen && entries_[i].key == key; i = entries_[i].outer) {
            ++looked;
            if (holds(entries_[i], at) && !fn(entries_[i])) {
                break;
            }
        }
        return looked;
    }

    bool empty() const noexcept { return entries_.empty(); }

private:
    static bool holds(const Entry& e, std::uint32_t at) {
        return e.begin <= at && (at < e.end || e.end == kOpen);
    }

    std::vector<Entry> entries_;
};

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_SUPPORT_SCOPED_ROWS_HPP
