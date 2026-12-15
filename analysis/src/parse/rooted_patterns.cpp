#include "analysis/parse/rooted_patterns.hpp"

#include "analysis/parse/parser_pool.hpp"

#include <cstddef>

namespace ulsp::analysis::parse {
namespace {

bool is_space(char c) {
    return c == ' ' || c == '\n' || c == '\t' || c == '\r';
}

bool in_capture_name(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '.' || c == '-';
}

/// Reads a query's text one top-level pattern at a time.
class Scanner {
public:
    explicit Scanner(std::string_view text) : text_(text) {}

    /// Past whitespace and `;` comments. False at the end of the text.
    bool skip_trivia() {
        while (at_ < text_.size()) {
            if (text_[at_] == ';') {
                at_ = text_.find('\n', at_);
                if (at_ == std::string_view::npos) {
                    at_ = text_.size();
                }
            } else if (is_space(text_[at_])) {
                ++at_;
            } else {
                return true;
            }
        }
        return false;
    }

    /// The pattern that starts here, with the quantifier and captures after
    /// it; empty when what starts here is not one this scanner reads.
    std::string_view pattern() {
        const auto start = at_;
        if (!(text_[at_] == '"' ? string() : group())) {
            return {};
        }
        auto end = at_;
        while (skip_trivia()) {
            if (text_[at_] == '*' || text_[at_] == '+' || text_[at_] == '?') {
                ++at_;
            } else if (text_[at_] == '@') {
                for (++at_; at_ < text_.size() && in_capture_name(text_[at_]); ++at_) {
                }
            } else {
                break;
            }
            end = at_;
        }
        return text_.substr(start, end - start);
    }

private:
    bool string() {
        for (++at_; at_ < text_.size(); ++at_) {
            if (text_[at_] == '\\') {
                ++at_;
            } else if (text_[at_] == '"') {
                ++at_;
                return true;
            }
        }
        return false;
    }

    bool group() {
        if (text_[at_] != '(' && text_[at_] != '[') {
            return false; // a bare `_`, or syntax newer than this scanner
        }
        std::size_t depth = 0;
        while (at_ < text_.size()) {
            const char c = text_[at_];
            if (c == '"') {
                if (!string()) {
                    return false;
                }
                continue;
            }
            if (c == ';') {
                (void)skip_trivia();
                continue;
            }
            ++at_;
            if (c == '(' || c == '[') {
                ++depth;
            } else if ((c == ')' || c == ']') && --depth == 0) {
                return true;
            }
        }
        return false;
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

/// `(program ...` or `((program ...) (#predicate ...))`.
bool starts_at(std::string_view pattern, std::string_view root_type) {
    std::size_t at = 0;
    while (at < pattern.size() && (pattern[at] == '(' || is_space(pattern[at]))) {
        ++at;
    }
    if (at == 0 || !pattern.substr(at).starts_with(root_type)) {
        return false;
    }
    const auto after = at + root_type.size();
    return after < pattern.size() && (is_space(pattern[after]) || pattern[after] == '(' ||
                                      pattern[after] == ')' || pattern[after] == '[');
}

} // namespace

std::string root_node_type(const TSLanguage* language) {
    const auto tree =
        parse({.language = language, .bytes = {}, .old_tree = nullptr, .included_ranges = {}}, {});
    const TSNode root = ts_tree_root_node(tree.value().get());
    return ts_node_is_error(root) ? std::string{} : std::string(ts_node_type(root));
}

RootedSplit split_rooted_patterns(std::string_view query, std::string_view root_type) {
    RootedSplit out;
    Scanner scanner(query);
    while (!root_type.empty() && scanner.skip_trivia()) {
        const auto pattern = scanner.pattern();
        if (pattern.empty()) {
            return {std::string(query), {}};
        }
        auto& part = starts_at(pattern, root_type) ? out.rooted : out.anywhere;
        part += pattern;
        part += '\n';
    }
    if (out.rooted.empty()) {
        return {std::string(query), {}};
    }
    return out;
}

} // namespace ulsp::analysis::parse
