#include "index/delegates.hpp"

#include "analysis/extract/file_facts.hpp"
#include "engine/index/queries.hpp"
#include "index/asked_arity.hpp"
#include "index/elixir_aliases.hpp"
#include "index/file_now.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::indexer {
namespace {

constexpr std::string_view keyword = "defdelegate";

/// Whether `quote` begins a text of more than one line, `"""`, at the begin of `text`.
bool in_threes(std::string_view text, char quote) {
    return text.size() > 2 && text[0] == quote && text[1] == quote && text[2] == quote;
}

/// Where the sigil at `at` ends, `~s(to: Till)`; the byte behind `at` where none begins there.
std::size_t end_of_sigil(std::string_view text, std::size_t at) {
    const auto open =
        text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ", at + 1);
    if (open == std::string_view::npos || open == at + 1) {
        return at + 1;
    }
    constexpr std::string_view opens = "([{<";
    constexpr std::string_view closes = ")]}>";
    const auto kind = opens.find(text[open]);
    const char close = kind == std::string_view::npos ? text[open] : closes[kind];
    auto end = open + 1;
    while (end < text.size() && text[end] != close) {
        end += text[end] == '\\' ? 2U : 1U;
    }
    return std::min(end + 1, text.size());
}

/// What `key`, `to:`, has among the options of the `defdelegate` that `text` is; "" where it is not
/// there. What the head has of it, a string or a comment is none: `open(n \\ "to: go")`.
std::string_view option(std::string_view text, std::string_view key) {
    constexpr std::string_view blanks = " \t\r\n";
    // The brackets and the quotes around a byte. A quote of three is a 'd' or an 's' there.
    std::vector<char> around;
    // `defdelegate(open(n), to: Till)`
    const std::size_t own = text.substr(keyword.size()).starts_with('(') ? 1 : 0;
    for (auto i = keyword.size(); i < text.size();) {
        const char c = text[i];
        const char in = around.empty() ? '\0' : around.back();
        const auto rest = text.substr(i);
        if (in == '"' || in == '\'' || in == 'd' || in == 's') {
            const char quote = in == 'd' ? '"' : in == 's' ? '\'' : in;
            const bool whole = quote == in ? c == quote : in_threes(rest, quote);
            if (whole) {
                around.pop_back();
            } else if (rest.starts_with("#{")) {
                around.push_back('{');
            }
            i += whole ? (quote == in ? 1U : 3U) : (c == '\\' || rest.starts_with("#{") ? 2U : 1U);
        } else if (c == '"' || c == '\'') {
            const bool threes = in_threes(rest, c);
            around.push_back(threes ? (c == '"' ? 'd' : 's') : c);
            i += threes ? 3U : 1U;
        } else if (c == '#') { // up to the end of the line
            i = std::min(text.find('\n', i), text.size());
        } else if (c == '?' && !name_byte(text[i - 1])) { // `?"`, and not `open?(n)`
            i += rest.starts_with("?\\") ? 3U : 2U;
        } else if (c == '~') {
            i = end_of_sigil(text, i);
        } else if (around.size() == own && rest.starts_with(key) &&
                   (blanks.find(text[i - 1]) != std::string_view::npos || text[i - 1] == ',')) {
            auto begin = text.find_first_not_of(blanks, i + key.size());
            while (begin != std::string_view::npos && text[begin] == '#') {
                begin = text.find_first_not_of(blanks, text.find('\n', begin));
            }
            return begin == std::string_view::npos
                       ? std::string_view{}
                       : text.substr(begin, text.find_first_of(" \t\r\n,])", begin) - begin);
        } else {
            if (c == '(' || c == '[' || c == '{') {
                around.push_back(c);
            } else if ((c == ')' || c == ']' || c == '}') && !around.empty()) {
                around.pop_back();
            }
            ++i;
        }
    }
    return {};
}

} // namespace

Delegated delegated(std::string_view definition) {
    return definition.starts_with(keyword)
               ? Delegated{option(definition, "to:"), option(definition, "as:")}
               : Delegated{};
}

std::optional<std::string> Delegates::to(Row row) const {
    const auto file = snap_.row_file(row);
    const auto& record = *snap_.files()[file];
    if (snap_.symbols().language(row) != "elixir") {
        return std::nullopt;
    }
    const auto& indexed = record.extracted->surface().defs;
    const auto was = snap_.row_def(row);
    if (indexed.name_range[was].bytes.begin - indexed.range[was].bytes.begin <= keyword.size()) {
        return std::nullopt; // `def open`: most are, and for those no file is read
    }
    const FileNow now(snap_, scan_, file);
    const auto def = now.surface() == nullptr ? analysis::extract::kNone : now.def_of(row);
    if (def == analysis::extract::kNone) {
        return std::nullopt;
    }
    const auto& defs = now.surface()->defs;
    const auto range = defs.range[def].bytes;
    const auto [module, as] = delegated(now.text().substr(range.begin, range.end - range.begin));
    return module.empty() || !as.empty()
               ? std::nullopt
               : std::optional(ElixirAliases(*now.surface(), now.text())
                                   .whole(module, defs.name_range[def].bytes.begin));
}

std::vector<Delegates::Row> Delegates::taking(Row row, Row module) const {
    const auto& t = snap_.symbols();
    const auto takes = [&](Row each) {
        return analysis::extract::takes_of(
            snap_.files()[snap_.row_file(each)]->extracted->surface(), snap_.row_def(each));
    };
    const auto own = takes(row);
    auto rows = named_whole(snap_, t.name(row), t.language(row),
                            std::string(t.qualified_name(module)) + "." + std::string(t.name(row)));
    std::erase_if(rows, [&](Row each) {
        const auto its = takes(each);
        return each == row || !own || !its || own->most < its->least || its->most < own->most;
    });
    return rows;
}

std::vector<Delegates::Row> Delegates::targets(Row row) const {
    const auto& t = snap_.symbols();
    std::vector<Row> out;
    if (const auto module = to(row)) {
        const auto last = last_part(*module);
        for (const QueryEdge& e : snap_.graph().out(snap_.row_node(row))) {
            const Row named = snap_.graph().ref(e.node).row;
            if (certain(e) && named != kNoIndex && last_part(t.name(named)) == last) {
                const auto its = taking(row, named);
                out.insert(out.end(), its.begin(), its.end());
            }
        }
    }
    return out;
}

std::vector<QueryEdge> Delegates::of(std::uint32_t node) const {
    const auto& t = snap_.symbols();
    const Row row = snap_.graph().ref(node).row;
    std::vector<QueryEdge> out;
    if (row == kNoIndex || t.language(row) != "elixir") {
        return out;
    }
    const auto add = [&](Row each) {
        out.push_back({.node = snap_.row_node(each), .kind = analysis::graph::EdgeKind::overrides});
    };
    std::ranges::for_each(targets(row), add);
    if (const Row module = t.parent[row]; module != analysis::index::SymbolTable::kNoRow) {
        for (const QueryEdge& e : snap_.graph().in(snap_.row_node(module))) {
            const Row from = snap_.graph().ref(e.node).row;
            if (certain(e) && from != kNoIndex && t.name(from) == t.name(row)) {
                const auto its = targets(from);
                if (std::ranges::find(its, row) != its.end()) {
                    add(from);
                }
            }
        }
    }
    return out;
}

std::string Delegates::outside(std::uint32_t node) const {
    const Row row = snap_.graph().ref(node).row;
    const auto module = row == kNoIndex ? std::nullopt : to(row);
    return module && targets(row).empty() ? *module : std::string{};
}

} // namespace ulsp::indexer
