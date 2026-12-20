// Reads a tree-sitter query's text one top-level pattern at a time, for the
// passes that divide or rewrite a query before it compiles
// (rooted_patterns.cpp, leading_runs.cpp). Internal to analysis/src/parse.
#ifndef ULSP_ANALYSIS_SRC_PARSE_QUERY_SCANNER_HPP
#define ULSP_ANALYSIS_SRC_PARSE_QUERY_SCANNER_HPP

#include <cstddef>
#include <string_view>

namespace ulsp::analysis::parse::detail {

inline bool is_space(char c) {
    return c == ' ' || c == '\n' || c == '\t' || c == '\r';
}

inline bool in_capture_name(char c) {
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

    /// Past the parenthesised group or alternation that starts here; false
    /// when none does, or it does not close.
    bool skip_group() { return group(); }

    /// Past a `@capture` that starts here; false when none does.
    bool skip_capture() {
        if (at_ >= text_.size() || text_[at_] != '@') {
            return false;
        }
        for (++at_; at_ < text_.size() && in_capture_name(text_[at_]); ++at_) {
        }
        return true;
    }

    std::string_view rest() const { return text_.substr(at_); }

    std::size_t at() const { return at_; }

    void skip(std::size_t bytes) { at_ += bytes; }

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

} // namespace ulsp::analysis::parse::detail

#endif // ULSP_ANALYSIS_SRC_PARSE_QUERY_SCANNER_HPP
