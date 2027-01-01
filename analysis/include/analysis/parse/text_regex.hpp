// A regex that a query asks of a file's text, as long as whoever wrote the file likes.
//
// libstdc++ before GCC 16 matches with a function that calls itself for each character, 190 to 730
// bytes of stack for each with the patterns of our queries: a name of 5,400 characters ended the
// published Linux binary, whose threads have 1 MiB. Its other way of matching keeps the states it
// is in and reads the text in a loop. It gives the same answers at three times the instructions,
// so only a text over kShort is matched so, and its regex is compiled when the first one comes.
//
// It cannot look back at what a group matched (`\1`). Such a pattern matches no text over kShort,
// on every system, and tells() says that this is no answer: a plugin that has one for names and
// short words has its answers.
#ifndef ULSP_ANALYSIS_PARSE_TEXT_REGEX_HPP
#define ULSP_ANALYSIS_PARSE_TEXT_REGEX_HPP

#include "engine/core/once.hpp"

#include <cstddef>
#include <memory>
#include <regex>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {

class TextRegex {
public:
    /// Throws ConfigError, which names `what`, when `pattern` is no ECMAScript regex.
    TextRegex(std::string_view pattern, const std::string& what);

    /// The regex to give std::regex_search and its like for `text`. Of any thread.
    [[nodiscard]] const std::regex& of(std::string_view text) const;

    /// Whether that says which it is where it matches nothing in `text`.
    [[nodiscard]] bool tells(std::string_view text) const noexcept {
        return text.size() <= kShort || !looks_back_;
    }

private:
    static constexpr std::size_t kShort = 256; // 186 KiB of stack for the worst of our patterns

    struct Looping {
        core::Once once;
        std::regex regex;
    };

    std::string pattern_;
    bool looks_back_;
    std::regex short_;
    std::unique_ptr<Looping> long_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_TEXT_REGEX_HPP
