// An import statement of Python, taken apart in its text: the facts say what it names, and an edit
// needs to know where.
#ifndef ULSP_ENGINE_SRC_EDIT_PYTHON_STATEMENT_HPP
#define ULSP_ENGINE_SRC_EDIT_PYTHON_STATEMENT_HPP

#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::edit::detail {

/// What a name is written with, whatever stands before it.
inline bool name_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || c == '_' ||
           u >= 0x80U;
}

/// Whether every part of `path` is a name that an import can write.
inline bool importable(std::string_view path) {
    char before = '/';
    for (const char c : path) {
        if ((c != '/' && !name_char(c)) || (before == '/' && c >= '0' && c <= '9')) {
            return false;
        }
        before = c;
    }
    return true;
}

/// `f` or `f as g`.
struct ImportItem {
    analysis::extract::Span whole;
    analysis::extract::Span name;
    std::string called; // the name it binds
};

/// `from <module> import <items>`, or the `<module> [as <items>]` of an `import`.
struct ImportStatement {
    bool from = false;
    analysis::extract::Span module;
    std::vector<ImportItem> items;
    bool renamed = false; // `import a.b as c`
};

/// Reads an import that parsed: what stands in one is names, dots, commas, brackets and comments.
class StatementReader {
public:
    StatementReader(std::string_view text, analysis::extract::Span range)
        : text_(text), at_(range.begin), end_(range.end) {}

    ImportStatement read() {
        ImportStatement out;
        auto word = next();
        if (said(word) == "from") {
            out.from = true;
            out.module = next();
            next(); // `import`
            word = next();
        } else {
            out.module = said(word) == "import" ? next() : word;
            out.renamed = said(next()) == "as";
            return out;
        }
        while (word.begin != word.end) {
            ImportItem item{word, word, std::string(said(word))};
            word = next();
            if (said(word) == "as") {
                const auto alias = next();
                item.whole.end = alias.end;
                item.called = said(alias);
                word = next();
            }
            out.items.push_back(std::move(item));
        }
        return out;
    }

private:
    std::string_view said(analysis::extract::Span span) const {
        return text_.substr(span.begin, span.end - span.begin);
    }

    /// The next name, dotted where a module is; empty at the end.
    analysis::extract::Span next() {
        while (at_ < end_ && !name_char(text_[at_]) && text_[at_] != '.' && text_[at_] != '*') {
            if (text_[at_] == '#') {
                at_ =
                    static_cast<std::uint32_t>(std::min<std::size_t>(text_.find('\n', at_), end_));
            } else {
                ++at_;
            }
        }
        const auto begin = at_;
        while (at_ < end_ && (name_char(text_[at_]) || text_[at_] == '.' || text_[at_] == '*')) {
            ++at_;
        }
        return {begin, at_};
    }

    std::string_view text_;
    std::uint32_t at_;
    std::uint32_t end_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_PYTHON_STATEMENT_HPP
