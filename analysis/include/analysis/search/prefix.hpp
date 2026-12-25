// Exact, prefix and misspelt name lookup: rows sorted by normalized name (lowercase
// alphanumerics, so `parse_config`, `parseConfig` and `ParseConfig` meet),
// binary-searched. The names live in one buffer, not one string per row, and
// rows that share a name share its bytes.
//
// Front-coding (plan slice 11) pays off past ~32 MB of names; at 1M symbols
// the plain buffer is ~15 MB, so it is not done.
#ifndef ULSP_ANALYSIS_SEARCH_PREFIX_HPP
#define ULSP_ANALYSIS_SEARCH_PREFIX_HPP

#include "analysis/support/bytes.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::search {

class PrefixIndex {
public:
    /// Rows in any order; finish() sorts.
    void add(std::uint32_t row, std::string_view name);
    void finish();

    /// Rows whose normalized name equals normalize(name).
    std::vector<std::uint32_t> exact(std::string_view name) const;
    /// Rows whose normalized name starts with normalize(prefix), shortest names first.
    std::vector<std::uint32_t> prefix(std::string_view prefix, std::size_t limit) const;
    /// Calls `found(row, edits)` for each row whose normalized name is normalize(name) but
    /// for at most `edits` characters inserted, dropped, changed or swapped with their
    /// neighbour, in name order. It walks the sorted names as the tree they are and leaves a
    /// branch where every name in it is further off. Nothing for a name over 128 characters.
    void near_names(std::string_view name, std::size_t edits,
                    const std::function<void(std::uint32_t row, std::size_t edits)>& found) const;

    /// A finished index as bytes, and back (what a cache persists).
    void save(BytesOut& out) const;
    void load(BytesIn& in, std::size_t table_rows);

    std::size_t size() const noexcept { return entries_.size(); }

    std::size_t memory_bytes() const noexcept {
        return buffer_.capacity() + entries_.capacity() * sizeof(Entry);
    }

private:
    struct Entry {
        std::uint32_t offset = 0;
        std::uint32_t length = 0;
        std::uint32_t row = 0;
    };

    std::string_view key(const Entry& e) const {
        return std::string_view(buffer_).substr(e.offset, e.length);
    }

    std::string buffer_;
    std::vector<Entry> entries_;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_PREFIX_HPP
