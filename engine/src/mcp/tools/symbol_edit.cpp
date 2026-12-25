#include "mcp/tools/symbol_edit.hpp"

#include "engine/core/one_line.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

using analysis::extract::DefHead;
using analysis::extract::Span;

/// `text` with the line ends of `file`.
std::string as_in(std::string_view file, std::string_view text) {
    const auto line = file.find('\n');
    const bool dos = line != std::string_view::npos && line != 0 && file[line - 1] == '\r';
    std::string out;
    for (const char c : text) {
        if (dos && c == '\n' && !out.ends_with('\r')) {
            out += '\r';
        }
        out += c;
    }
    return out;
}

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

std::string with_newline(std::string text) {
    if (!text.empty() && !text.ends_with('\n')) {
        text += '\n';
    }
    return text;
}

edit::TextEdit insertion_before(std::string_view file, std::uint32_t at, std::string text) {
    const auto line = static_cast<std::uint32_t>(file.substr(0, at).rfind('\n') + 1);
    if (blank(file.substr(line, at - line))) {
        return {line, line, with_newline(std::move(text))};
    }
    auto from = at;
    while (from > line && blank(file.substr(from - 1, 1))) {
        --from;
    }
    return {from, at, "\n" + with_newline(std::move(text))};
}

edit::TextEdit insertion_after(std::string_view file, std::uint32_t at, std::string text) {
    const bool starts_line = at == 0 || file[at - 1] == '\n';
    auto to = at;
    while (!starts_line && to < file.size() && blank(file.substr(to, 1))) {
        ++to;
    }
    return {at, to, (starts_line ? "" : "\n") + with_newline(std::move(text))};
}

/// The heads that the first definition in `text`, a part of `after`, has there. A route is
/// named in a decorator, and is none.
std::vector<DefHead> heads_in(const edit::Definitions& after, Span text) {
    const auto& defs = after.facts.defs;
    for (std::uint32_t row = 0; row < defs.size(); ++row) {
        const auto name = defs.name_range[row].bytes.begin;
        if (name >= text.begin && name < text.end &&
            defs.kind[row] != analysis::extract::DefKind::route) {
            auto heads = after.extents.heads[row];
            std::erase_if(heads, [&](const DefHead& h) { return h.at.begin < text.begin; });
            return heads;
        }
    }
    return {};
}

/// Puts a text in the place of a definition. What stands before it (`export`, a decorator, its
/// doc) stays, unless the text brings the same: then the text's is meant, from there on.
class Replacement {
public:
    Replacement(const analysis::parse::LanguageRegistry& languages,
                const analysis::parse::Language& language, const edit::Definitions& before,
                std::string text, const std::stop_token& stop)
        : languages_(languages), language_(language), before_(before), text_(std::move(text)),
          stop_(stop), own_(before.extents.target.own) {}

    PlannedEdit plan() {
        const auto& target = before_.extents.target;
        const auto tail = before_.text.substr(own_.end, target.whole.end - own_.end);
        const auto last = text_.find_last_not_of(" \t\r\n");
        const bool ends_it = last != std::string::npos && text_[last] == ';' &&
                             tail.find(';') != std::string_view::npos;
        const auto end = ends_it ? target.whole.end : own_.end;
        std::vector<std::uint32_t> starts{own_.begin};
        starts.insert(starts.end(), target.parts.begin(), target.parts.end());
        for (const auto begin : starts) {
            const edit::TextEdit e{begin, end, text_};
            const auto text = edit::apply_edits(before_.text, {e});
            const auto after = edit::read_definitions(languages_, language_, text,
                                                      analysis::extract::kNone, stop_);
            if (after.syntax_errors > before_.syntax_errors) {
                continue; // `export export function`
            }
            const auto brought =
                heads_in(after, {begin, begin + static_cast<std::uint32_t>(text_.size())});
            const auto& had = before_.extents.heads[before_.extents.row];
            const bool twice = std::ranges::any_of(had, [&](const DefHead& head) {
                return head.at.begin < begin && has_type(brought, head.type);
            });
            if (!twice) {
                return {{e}, {before_.extents.row}, dropped(begin, brought), {}};
            }
        }
        return {{{own_.begin, own_.end, text_}}, {before_.extents.row}, {}, {}}; // does not parse
    }

private:
    static bool has_type(const std::vector<DefHead>& heads, std::string_view type) {
        return std::ranges::find(heads, type, &DefHead::type) != heads.end();
    }

    /// The attributes the text takes the place of and does not have. Another doc is one.
    std::string dropped(std::uint32_t begin, const std::vector<DefHead>& brought) const {
        const auto given = core::one_line(text_);
        std::string out;
        for (const DefHead& head : before_.extents.heads[before_.extents.row]) {
            const auto was = core::one_line(
                std::string(before_.text.substr(head.at.begin, head.at.end - head.at.begin)));
            const bool replaced = head.type == "comment" && has_type(brought, head.type);
            if (head.at.begin >= begin && head.at.begin < own_.begin && !replaced &&
                given.find(was) == std::string::npos) {
                out += "goes too, for the text does not have it: " + was + "\n";
            }
        }
        return out;
    }

    const analysis::parse::LanguageRegistry& languages_;
    const analysis::parse::Language& language_;
    const edit::Definitions& before_;
    std::string text_;
    const std::stop_token& stop_;
    Span own_;
};

} // namespace

PlannedEdit plan_symbol_edit(const analysis::parse::LanguageRegistry& languages,
                             const analysis::parse::Language& language,
                             const edit::Definitions& before, SymbolEdit asked,
                             const std::stop_token& stop) {
    const auto row = before.extents.row;
    const auto& target = before.extents.target;
    PlannedEdit out;
    out.aim = {row, false};
    if (asked.op == "delete") {
        for (const Span part : target.cut) {
            out.edits.push_back({part.begin, part.end, ""});
        }
        out.refused = target.uncertain;
        return out;
    }
    if (asked.op == "replace_body") {
        out = Replacement(languages, language, before, std::move(asked.text), stop).plan();
    } else if (asked.op == "replace_signature") {
        const Span at = before.facts.defs.signature[row];
        out.edits.push_back({at.begin, at.end, std::move(asked.text)});
    } else {
        out.aim.beside = true;
        out.edits.push_back(asked.op == "insert_before"
                                ? insertion_before(before.text, target.whole.begin, asked.text)
                                : insertion_after(before.text, target.next, asked.text));
    }
    for (auto& e : out.edits) {
        e.text = as_in(before.text, e.text);
    }
    return out;
}

} // namespace ulsp::mcp::detail
