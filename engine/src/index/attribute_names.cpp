#include "index/attribute_names.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::indexer {
namespace {

constexpr std::string_view kBlank = " \t\r\n";

/// `text` without the blanks it ends with, and without each run of comments that it may end with.
/// There may be a `/*` or a `//` in a string, and which is one is not told from here: each that can
/// begin the comment is taken for it once.
std::vector<std::string_view> codes_of(std::string_view text) {
    std::vector<std::string_view> out{text};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto whole = out[i];
        const auto code = whole.substr(0, whole.find_last_not_of(kBlank) + 1); // npos + 1 is 0
        out[i] = code;
        if (code.ends_with("*/")) {
            const auto inside = code.substr(0, code.size() - 2);
            // No comment has the end of one in it, but at its own beginning: `/*/ one */`.
            const auto last = inside.rfind("*/");
            const bool first = last == std::string_view::npos || last == 0;
            for (auto at = inside.find("/*", first ? 0 : last - 1); at != std::string_view::npos;
                 at = inside.find("/*", at + 1)) {
                out.push_back(code.substr(0, at));
            }
        }
        if (whole.find('\n', code.size()) != std::string_view::npos) {
            for (auto at = code.find("//", code.rfind('\n') + 1); at != std::string_view::npos;
                 at = code.find("//", at + 1)) {
                out.push_back(code.substr(0, at));
            }
        }
    }
    return out;
}

/// What may stand before `word` where one of `texts` ends with it.
std::vector<std::string_view> before(const std::vector<std::string_view>& texts,
                                     std::string_view word) {
    std::vector<std::string_view> out;
    for (const auto text : texts) {
        for (const auto code : codes_of(text)) {
            if (code.ends_with(word)) {
                out.push_back(code.substr(0, code.size() - word.size()));
            }
        }
    }
    return out;
}

} // namespace

bool behind_a_dot(std::string_view text, std::string_view owner, std::string_view word) {
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        std::vector<std::string_view> left{text.substr(0, at)};
        auto rest = owner; // `A.B`, and `A . B` is the same
        while (!left.empty() && !rest.empty()) {
            const auto dot = rest.rfind('.') + 1; // npos + 1 is 0
            left = before(before(left, "."), rest.substr(dot));
            rest = rest.substr(0, dot == 0 ? 0 : dot - 1);
        }
        if (!left.empty()) {
            return true;
        }
    }
    return false;
}

bool takes_types(std::string_view text, std::string_view word) {
    const auto full = std::string(word) + "Attribute";
    for (auto at = text.find('<'); at != std::string_view::npos; at = text.find('<', at + 1)) {
        if (std::ranges::any_of(codes_of(text.substr(0, at)), [&](std::string_view code) {
                return code.ends_with(word) || code.ends_with(full);
            })) {
            return true;
        }
    }
    return false;
}

std::string attribute_name(std::string_view written) {
    std::string out;
    while (!written.empty()) {
        std::size_t length = 1;
        if (written.starts_with("/*")) {
            const auto end = written.find("*/", 2);
            length = end == std::string_view::npos ? written.size() : end + 2;
        } else if (written.starts_with("//")) {
            length = std::min(written.find('\n'), written.size());
        } else if (kBlank.find(written.front()) == std::string_view::npos) {
            out.push_back(written.front());
        }
        written.remove_prefix(length);
    }
    return out;
}

} // namespace ulsp::indexer
