#include "mcp/tools/symbol_edit.hpp"

#include "edit/reindent.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <optional>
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

constexpr const char* indented_note = "its lines are indented as those of the place are\n";

/// What of the text, a part of `after`, is not in what the definition `row` of `before` is in: ""
/// where all of it is. Where indentation is the syntax, a method that is written from the first
/// column is not, and nor is a statement that defines nothing.
std::string astray(const analysis::parse::Language& language, const edit::Definitions& before,
                   std::uint32_t row, const edit::Definitions& after, Span text,
                   const std::stop_token& stop) {
    const auto owner = [](const edit::Definitions& in, std::uint32_t of) {
        const auto parent = in.facts.defs.parent[of];
        return parent == analysis::extract::kNone
                   ? std::string_view()
                   : in.facts.str(in.facts.defs.qualified_name[parent]);
    };
    const auto place = [](std::string_view whole) {
        return whole.empty() ? std::string("in none") : "in `" + std::string(whole) + "`";
    };
    const auto& defs = after.facts.defs;
    const auto in_text = [&](std::uint32_t of) {
        const auto name = defs.name_range[of].bytes.begin;
        return name >= text.begin && name < text.end;
    };
    for (std::uint32_t of = 0; of < defs.size(); ++of) {
        const auto parent = defs.parent[of];
        const bool counts = in_text(of) && defs.kind[of] != analysis::extract::DefKind::route &&
                            (parent == analysis::extract::kNone || !in_text(parent));
        if (counts && owner(after, of) != owner(before, row)) {
            return "`" + std::string(after.facts.str(defs.name[of])) + "` would be " +
                   place(owner(after, of)) + ", and what is asked for is " +
                   place(owner(before, row));
        }
    }
    constexpr std::size_t longest = 60;
    const auto statement = edit::misplaced_statement(
        language, after.text, text, edit::indentation(before.text, before.extents.target.own.begin),
        stop);
    return statement.empty()
               ? std::string()
               : "`" + core::one_line(std::string(core::utf8::head(statement, longest))) +
                     "` would not be beside `" +
                     std::string(before.facts.str(before.facts.defs.name[row])) +
                     "`, for its line does not begin as that one's";
}

/// Puts a text in the place of a definition. What stands before it (`export`, a decorator, its
/// doc) stays, unless the text brings the same: then the text's is meant, from there on. It is put
/// as it is given, or, where that does not stand as the definition does, with its indentation.
class Replacement {
public:
    Replacement(const analysis::parse::LanguageRegistry& languages,
                const analysis::parse::Language& language, const edit::Definitions& before,
                std::string text, const std::stop_token& stop)
        : languages_(languages), language_(language), before_(before), text_(std::move(text)),
          stop_(stop), own_(before.extents.target.own) {}

    PlannedEdit plan() {
        if (auto as_given = attempt(text_)) {
            return std::move(*as_given);
        }
        if (const auto indented = edit::reindented(
                language_, text_, edit::indentation(before_.text, own_.begin), true, stop_)) {
            if (auto moved = attempt(*indented)) {
                moved->notes += indented_note;
                return std::move(*moved);
            }
        }
        return elsewhere_ ? std::move(*elsewhere_) // C++'s `void A::go()` is in no other one
                          : PlannedEdit{{{own_.begin, own_.end, text_}}, // does not parse
                                        {before_.extents.row},
                                        {},
                                        {}};
    }

private:
    /// `put` where it parses and stands as the definition does. One that parses, and stands
    /// elsewhere, is remembered.
    std::optional<PlannedEdit> attempt(const std::string& put) {
        const auto& target = before_.extents.target;
        const auto tail = before_.text.substr(own_.end, target.whole.end - own_.end);
        const auto last = put.find_last_not_of(" \t\r\n");
        const bool ends_it = last != std::string::npos && put[last] == ';' &&
                             tail.find(';') != std::string_view::npos;
        const auto end = ends_it ? target.whole.end : own_.end;
        std::vector<std::uint32_t> starts{own_.begin};
        starts.insert(starts.end(), target.parts.begin(), target.parts.end());
        for (const auto begin : starts) {
            const edit::TextEdit e{begin, end, put};
            const auto text = edit::apply_edits(before_.text, {e});
            const auto after = edit::read_definitions(languages_, language_, text,
                                                      analysis::extract::kNone, stop_);
            if (after.syntax_errors > before_.syntax_errors) {
                continue; // `export export function`
            }
            const Span its{begin, begin + static_cast<std::uint32_t>(put.size())};
            const auto brought = heads_in(after, its);
            const auto& had = before_.extents.heads[before_.extents.row];
            const bool twice = std::ranges::any_of(had, [&](const DefHead& head) {
                return head.at.begin < begin && has_type(brought, head.type);
            });
            if (twice) {
                continue;
            }
            PlannedEdit out{{e}, {before_.extents.row}, dropped(begin, brought), {}};
            auto stray = astray(language_, before_, before_.extents.row, after, its, stop_);
            if (stray.empty()) {
                return out;
            }
            if (!elsewhere_) {
                out.astray = edit::indentation_nests(language_.id()) ? std::move(stray) : "";
                elsewhere_ = std::move(out);
            }
        }
        return std::nullopt;
    }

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
    std::optional<PlannedEdit> elsewhere_;
};

/// Puts a text beside a definition, by the same rule.
PlannedEdit insertion(const analysis::parse::LanguageRegistry& languages,
                      const analysis::parse::Language& language, const edit::Definitions& before,
                      const SymbolEdit& asked, const std::stop_token& stop) {
    const auto row = before.extents.row;
    const auto& target = before.extents.target;
    const auto put = [&](const std::string& text) {
        return PlannedEdit{{asked.op == "insert_before"
                                ? insertion_before(before.text, target.previous, text)
                                : insertion_after(before.text, target.next, text)},
                           {row, true},
                           {},
                           {}};
    };
    const auto stands = [&](PlannedEdit& plan) {
        const auto& e = plan.edits.front();
        const auto text = edit::apply_edits(before.text, plan.edits);
        const auto after =
            edit::read_definitions(languages, language, text, analysis::extract::kNone, stop);
        if (after.syntax_errors > before.syntax_errors) {
            return false; // which is told first
        }
        plan.astray = astray(language, before, row, after,
                             {e.begin, e.begin + static_cast<std::uint32_t>(e.text.size())}, stop);
        return plan.astray.empty();
    };
    auto as_given = put(asked.text);
    if (stands(as_given)) {
        return as_given;
    }
    if (const auto indented = edit::reindented(
            language, asked.text, edit::indentation(before.text, target.own.begin), false, stop)) {
        auto moved = put(*indented);
        if (stands(moved)) {
            moved.notes = indented_note;
            return moved;
        }
    }
    if (!edit::indentation_nests(language.id())) {
        as_given.astray.clear(); // a method of Go, which is its type's wherever it stands
    }
    return as_given;
}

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
        out = insertion(languages, language, before, asked, stop);
    }
    for (auto& e : out.edits) {
        e.text = as_in(before.text, e.text);
    }
    return out;
}

} // namespace ulsp::mcp::detail
