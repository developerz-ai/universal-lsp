// Where places of a text are, for a reader: each with its line and that line's code.
#ifndef ULSP_ENGINE_SRC_INDEX_TEXT_LINES_HPP
#define ULSP_ENGINE_SRC_INDEX_TEXT_LINES_HPP

#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/name_uses.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {

/// The lines of a text, for places that mostly come in order: each is found once.
class Lines {
public:
    static constexpr std::size_t shown_bytes = 160;

    explicit Lines(std::string_view text) : text_(text) { enter(0); }

    /// The place at `begin`, with its line for a reader.
    NameUse use(std::uint32_t file, std::uint32_t begin, std::size_t length) {
        if (begin < begin_) {
            line_ = 0;
            enter(0);
        }
        while (end_ < begin) {
            ++line_;
            enter(end_ + 1);
        }
        auto line = text_.substr(code_, shown_bytes + 1);
        line = line.substr(0, line.find_first_of("\r\n", std::min(begin - code_, line.size())));
        const auto shown = core::utf8::head(line, shown_bytes);
        std::string code = core::one_line(std::string(shown));
        if (shown.size() < line.size()) {
            code += "…";
        }
        return {file, begin, begin + static_cast<std::uint32_t>(length), line_, std::move(code)};
    }

private:
    void enter(std::size_t begin) {
        begin_ = begin;
        end_ = std::min(text_.find('\n', begin), text_.size());
        code_ = std::min(text_.find_first_not_of(" \t", begin), end_);
    }

    std::string_view text_;
    std::size_t begin_ = 0;
    std::size_t end_ = 0;
    std::size_t code_ = 0; // the first byte that is no indentation
    std::uint32_t line_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TEXT_LINES_HPP
