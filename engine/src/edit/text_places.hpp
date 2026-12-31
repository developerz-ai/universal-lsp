// Places of a text that are asked about one after the other, each in the time of what lies between
// it and the last: a bundle is one line of a megabyte, and has thousands of them.
#ifndef ULSP_ENGINE_SRC_EDIT_TEXT_PLACES_HPP
#define ULSP_ENGINE_SRC_EDIT_TEXT_PLACES_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

/// What a path or a module is written with, whatever the file.
inline bool path_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') ||
           u >= 0x80U || std::string_view("_-./@#~+").find(c) != std::string_view::npos;
}

/// What a part of one is.
inline bool word_char(char c) {
    return path_char(c) && std::string_view("./@#~+").find(c) == std::string_view::npos;
}

/// The line that a place is in.
class LineAt {
public:
    explicit LineAt(std::string_view text) : text_(text), end_(text.find('\n')) {}

    /// Goes to the line of byte `at`, which is in this one or below.
    void go(std::size_t at) {
        while (end_ < at) { // npos is not
            begin_ = end_ + 1;
            end_ = text_.find('\n', begin_);
            ++number_;
        }
    }

    std::size_t begin() const noexcept { return begin_; }

    /// Its line break; npos: there is none.
    std::size_t end() const noexcept { return end_; }

    std::uint32_t number() const noexcept { return number_; } // 1-based

private:
    std::string_view text_;
    std::size_t begin_ = 0;
    std::size_t end_;
    std::uint32_t number_ = 1;
};

/// What an answer shows of the line of `text` that begins at `begin`.
inline std::string shown_line(std::string_view text, std::size_t begin) {
    constexpr std::size_t longest = 160;
    auto line = text.substr(begin, text.find('\n', begin) - begin);
    line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
    return core::one_line(std::string(core::utf8::head(line, longest)));
}

/// Where the imports of a file stand.
class ImportRanges {
public:
    explicit ImportRanges(const analysis::extract::FileFacts& facts) {
        ranges_.reserve(facts.imports.size());
        for (const auto& range : facts.imports.range) {
            ranges_.push_back(range.bytes);
        }
        std::ranges::sort(ranges_, {}, &analysis::extract::Span::begin);
        std::uint32_t end = 0; // of all before it: one may stand in another
        for (auto& range : ranges_) {
            end = range.end = std::max(range.end, end);
        }
    }

    bool hold(std::size_t at) const {
        const auto next =
            std::ranges::upper_bound(ranges_, at, {}, &analysis::extract::Span::begin);
        return next != ranges_.begin() && at < std::prev(next)->end;
    }

private:
    std::vector<analysis::extract::Span> ranges_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_TEXT_PLACES_HPP
