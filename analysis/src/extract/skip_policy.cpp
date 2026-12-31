#include "analysis/extract/skip_policy.hpp"

#include <algorithm>

namespace ulsp::analysis::extract {
namespace {

/// A smaller file is read whatever its lines are: it costs nothing.
constexpr std::size_t small_file = std::size_t{4} << 10;
/// People wrap before that; the longest they type, a paragraph or a table, ends before the other.
constexpr std::size_t long_line = 300;
constexpr std::size_t longest_typed = 2'000;
/// A program has more lines than a bundle that is one, with the comment at its end.
constexpr std::size_t fewest_typed = 3;
/// A bundle of several long lines, with short ones among them: a template, a stylesheet.
constexpr std::size_t large_bundle = std::size_t{16} << 10;

/// The lines of `text` one after the other.
template <class See>
void each_line(std::string_view text, See&& see) {
    for (std::size_t start = 0; start <= text.size();) {
        const auto end = std::min(text.find('\n', start), text.size());
        see(text.substr(start, end - start));
        start = end + 1;
    }
}

/// Whether the lines of `bytes` are long enough to look at each: few files are.
bool dense(std::string_view bytes) {
    const auto lines = static_cast<std::size_t>(std::ranges::count(bytes, '\n')) + 1;
    if (bytes.size() / lines > long_line) {
        return true;
    }
    // The start of a larger file may be the bundle, and the rest a table on short lines.
    const auto sample = bytes.substr(0, std::size_t{64} << 10);
    std::size_t sampled = 0;
    std::size_t longest = 0;
    each_line(sample, [&](std::string_view line) {
        ++sampled;
        longest = std::max(longest, line.size());
    });
    return longest >= 1'000 && sample.size() / sampled >= 200;
}

bool spaced(std::string_view line) {
    const auto blanks =
        std::ranges::count_if(line, [](char c) { return c == ' ' || c == '\t' || c == '\r'; });
    return static_cast<std::size_t>(blanks) * 12 > line.size();
}

/// Code without the spaces: a string has no brackets, a table of data (`{1,2},{3,4}`) none but
/// those around its rows, and what is typed has spaces.
bool packed(std::string_view line) {
    const auto statements = static_cast<std::size_t>(
        std::ranges::count_if(line, [](char c) { return c == '(' || c == ')' || c == ';'; }));
    const auto braces = static_cast<std::size_t>(
        std::ranges::count_if(line, [](char c) { return c == '{' || c == '}'; }));
    return statements * 200 >= line.size() && (statements + braces) * 25 >= line.size() &&
           !spaced(line);
}

/// Takes the comments from the start of each line, of the many languages that write them so.
class Comments {
public:
    /// `line`, or what stands behind the comment that it begins in or with: a licence may stand
    /// before a bundle.
    std::string_view past(std::string_view line) {
        auto rest = line;
        while (true) {
            if (!open_) {
                const auto text =
                    rest.substr(std::min(rest.find_first_not_of(" \t\r"), rest.size()));
                if (text.starts_with("//")) {
                    return {};
                }
                if (!text.starts_with("/*")) {
                    return rest;
                }
                rest = text.substr(2);
            }
            const auto end = rest.find("*/");
            open_ = end == std::string_view::npos;
            if (open_) {
                return {};
            }
            rest.remove_prefix(end + 2);
        }
    }

private:
    bool open_ = false;
};

/// What a program wrote on few lines, for no one to read. By the text alone: facts are kept by it,
/// and a bundle is as often called `app.js` as `app.min.js`. Of 985 files that were taken for one
/// by their mean line, in 22 repositories, 723 were sources with a long line. Beside too few lines
/// that are typed it takes one that nobody types, or code without spaces: a text or a key that a
/// source has cut into lines of 600 bytes is none.
bool minified(std::string_view bytes) {
    if (bytes.size() < small_file || !dense(bytes)) {
        return false;
    }
    std::size_t typed = 0;
    std::size_t packed_bytes = 0;
    std::size_t longest = 0;
    Comments comments;
    each_line(bytes, [&](std::string_view line) {
        longest = std::max(longest, line.size());
        const auto code = comments.past(line);
        if (line.size() > long_line) {
            packed_bytes += packed(code) ? code.size() : 0;
            typed += line.size() <= longest_typed && spaced(line) ? 1U : 0U;
        } else if (code.find_first_not_of(" \t\r") != std::string_view::npos) {
            ++typed;
        }
    });
    const bool code = packed_bytes >= bytes.size() / 2;
    return typed < fewest_typed ? code || longest > longest_typed
                                : code && bytes.size() >= large_bundle;
}

} // namespace

SkipReason classify(std::string_view bytes, const SkipPolicy& policy) {
    if (bytes.size() > policy.max_bytes) {
        return SkipReason::too_large;
    }
    if (bytes.substr(0, 8192).find('\0') != std::string_view::npos) {
        return SkipReason::binary;
    }
    return !policy.read_minified && minified(bytes) ? SkipReason::minified : SkipReason::none;
}

std::string_view to_string(SkipReason reason) noexcept {
    switch (reason) {
    case SkipReason::too_large:
        return "too-large";
    case SkipReason::minified:
        return "minified";
    case SkipReason::binary:
        return "binary";
    case SkipReason::none:
        break;
    }
    return "none";
}

} // namespace ulsp::analysis::extract
