#include "engine/edit/definition_guard.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <span>
#include <utility>

namespace ulsp::edit {
namespace {

using analysis::extract::DefHead;
using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::Span;

/// Where the bytes of a text are once edits are applied to it.
class Moved {
public:
    explicit Moved(std::vector<TextEdit> edits) : edits_(std::move(edits)) {
        std::ranges::stable_sort(edits_, {}, &TextEdit::begin);
        std::int64_t shift = 0;
        for (const auto& e : edits_) {
            const auto begin = static_cast<std::uint32_t>(e.begin + shift);
            written_.push_back({begin, begin + static_cast<std::uint32_t>(e.text.size())});
            shift += static_cast<std::int64_t>(e.text.size()) - (e.end - e.begin);
        }
    }

    /// The edit that replaces what is at `at`; nullptr when none does.
    const TextEdit* over(std::uint32_t at) const {
        const auto it = std::ranges::find_if(
            edits_, [&](const TextEdit& e) { return e.begin <= at && at < e.end; });
        return it == edits_.end() ? nullptr : &*it;
    }

    /// Of a byte no edit replaces: past what is inserted right before it.
    std::uint32_t to(std::uint32_t at) const {
        std::int64_t shift = 0;
        for (const auto& e : edits_) {
            if (e.end > at) {
                break;
            }
            shift += static_cast<std::int64_t>(e.text.size()) - (e.end - e.begin);
        }
        return static_cast<std::uint32_t>(at + shift);
    }

    /// The new texts, where they are now, and the one of an edit of `over`.
    const std::vector<Span>& written() const noexcept { return written_; }

    Span written(const TextEdit* e) const {
        return written_[static_cast<std::size_t>(e - edits_.data())];
    }

private:
    std::vector<TextEdit> edits_; // disjoint
    std::vector<Span> written_;   // of each
};

bool inside(std::uint32_t at, std::span<const Span> spans) {
    return std::ranges::any_of(spans, [&](Span s) { return s.begin <= at && at < s.end; });
}

std::string quoted(const Definitions& in, Span at) {
    constexpr std::size_t longest = 60;
    const auto text = core::one_line(std::string(in.text.substr(at.begin, at.end - at.begin)));
    const auto head = core::utf8::head(text, longest);
    return "`" + std::string(head) + (head.size() < text.size() ? "...`" : "`");
}

/// Whether definition `row` goes with `aim`: it is `aim`, in it, or part of what belongs to it.
/// One that is declared in the same node (`int a, b;`) is not.
bool goes_with(const Definitions& before, std::uint32_t row, std::uint32_t aim) {
    const auto& defs = before.facts.defs;
    for (auto up = row; up != kNone; up = defs.parent[up]) {
        if (up == aim) {
            return true;
        }
    }
    const Span own = defs.range[row].bytes;
    const Span whole = before.extents.target.whole;
    const bool in_it = whole.begin <= own.begin && own.end <= whole.end;
    return in_it && (!(own == defs.range[aim].bytes) || defs.kind[row] == DefKind::route);
}

class Comparison {
public:
    Comparison(const Definitions& before, const std::vector<TextEdit>& edits,
               const Definitions& after, Aim aim)
        : before_(before), after_(after), aim_(aim), moved_(edits) {
        for (std::uint32_t row = 0; row < after.facts.defs.size(); ++row) {
            named_at_.emplace(after.facts.defs.name_range[row].bytes.begin, row);
        }
    }

    std::vector<Harm> run() {
        std::vector<Harm> out;
        const auto& defs = before_.facts.defs;
        now_.assign(defs.size(), {}); // a parent stands before what it holds
        for (std::uint32_t row = 0; row < defs.size(); ++row) {
            now_[row] = find(row);
            if (aim_.row != kNone && !aim_.beside && goes_with(before_, row, aim_.row)) {
                continue;
            }
            if (now_[row].row == kNone) {
                out.push_back({row, {}});
            } else if (auto change = change_of(row); !change.empty()) {
                out.push_back({row, std::move(change)});
            }
        }
        return out;
    }

private:
    /// Which definition of the edited file one of the file before is.
    struct Now {
        std::uint32_t row = kNone;
        bool written = false; // the new text has it again: under what heads is its own matter
    };

    Now find(std::uint32_t row) {
        const auto& was = before_.facts.defs;
        const auto& is = after_.facts.defs;
        const Span name = was.name_range[row].bytes;
        const TextEdit* edit = moved_.over(name.begin);
        if (edit == nullptr) {
            const auto [first, last] = named_at_.equal_range(moved_.to(name.begin));
            const auto same = std::find_if(
                first, last, [&](const auto& at) { return is.kind[at.second] == was.kind[row]; });
            const auto it = same == last ? first : same;
            return it == last ? Now{} : take(it, false);
        }
        // Of a name alone, whatever stands there is the definition: `run` is now `run: start`,
        // and Python's `LIMIT` no constant as `limit`. In a longer text it has to have its name.
        const bool renamed = edit->begin == name.begin && edit->end <= name.end;
        const Span text = moved_.written(edit);
        const auto qualified = before_.facts.str(was.qualified_name[row]);
        const auto it = std::ranges::find_if(named_at_, [&](const auto& at) {
            return renamed ? text.begin <= at.first && at.first < text.end
                           : inside(at.first, moved_.written()) &&
                                 is.kind[at.second] == was.kind[row] &&
                                 after_.facts.str(is.qualified_name[at.second]) == qualified;
        });
        return it == named_at_.end() ? Now{} : take(it, !renamed);
    }

    Now take(std::multimap<std::uint32_t, std::uint32_t>::iterator it, bool written) {
        const Now found{it->second, written};
        named_at_.erase(it);
        return found;
    }

    std::string change_of(std::uint32_t row) const {
        const auto& is = after_.facts.defs;
        const auto parent = before_.facts.defs.parent[row];
        const auto around = is.parent[now_[row].row];
        const bool elsewhere = parent == kNone
                                   ? around != kNone
                                   : now_[parent].row != kNone && now_[parent].row != around;
        if (elsewhere) {
            return around == kNone
                       ? "would be in no other definition"
                       : "would be in `" +
                             std::string(after_.facts.str(is.qualified_name[around])) + "`";
        }
        // A name may say a kind (Python's `LIMIT`), and a base's its members': a rename may
        // change one.
        const auto kind = is.kind[now_[row].row];
        if (aim_.row != kNone && row != aim_.row && kind != before_.facts.defs.kind[row]) {
            return "would be a " + std::string(analysis::extract::to_string(kind));
        }
        return now_[row].written ? std::string() : other_heads(row);
    }

    std::string other_heads(std::uint32_t row) const {
        const auto& defs = before_.facts.defs;
        if (aim_.row != kNone && !aim_.beside &&
            before_.facts.str(defs.qualified_name[row]) ==
                before_.facts.str(defs.qualified_name[aim_.row])) {
            return {}; // the next clause of one function has what was said of the first
        }
        const auto& had = before_.extents.heads[row];
        const auto& has = after_.extents.heads[now_[row].row];
        const auto kept = [&](const DefHead& head, const DefHead& is) {
            const auto at = moved_.to(head.at.begin);
            return moved_.over(head.at.begin) == nullptr && is.at.begin <= at && at < is.at.end;
        };
        // A route is an attribute of the function that serves it, and may go or change.
        const auto aimed_at = [&](const DefHead& head) {
            const Span whole = before_.extents.target.whole;
            return aim_.row != kNone && !aim_.beside && whole.begin <= head.at.begin &&
                   head.at.end <= whole.end;
        };
        for (const DefHead& head : had) {
            if (!aimed_at(head) &&
                std::ranges::none_of(has, [&](const DefHead& is) { return kept(head, is); })) {
                return "would lose " + quoted(before_, head.at);
            }
        }
        for (const DefHead& head : has) {
            const auto is_kept = [&](const DefHead& h) { return kept(h, head); };
            const bool asked = inside(head.at.begin, moved_.written()) &&
                               (aim_.beside ? row == aim_.row : std::ranges::any_of(had, aimed_at));
            if (asked || std::ranges::any_of(had, is_kept)) {
                continue;
            }
            // A comment means nothing to a compiler: one that was no doc may turn into one. The
            // doc of another definition may not.
            if (head.type != "comment" ||
                std::ranges::any_of(before_.extents.heads, [&](const auto& heads) {
                    return std::ranges::any_of(heads, is_kept);
                })) {
                return "would get " + quoted(after_, head.at);
            }
        }
        return {};
    }

    const Definitions& before_;
    const Definitions& after_;
    Aim aim_;
    Moved moved_;
    std::multimap<std::uint32_t, std::uint32_t> named_at_; // of `after`, by where the name starts
    std::vector<Now> now_;                                 // per row of `before`
};

} // namespace

Definitions read_definitions(const analysis::parse::LanguageRegistry& languages,
                             const analysis::parse::Language& language, std::string_view text,
                             std::uint32_t row, const std::stop_token& stop) {
    Definitions out;
    out.text = text;
    out.extents.row = row;
    auto tree = analysis::parse::parse({language.ts_language(), text, nullptr, {}}, stop);
    if (tree) {
        out.syntax_errors = syntax_error_count(tree.value().get());
        auto facts = analysis::extract::extract_from_tree(
            language, tree.value().get(), text,
            {.registry = &languages, .stop = stop, .skip = {}, .extents = &out.extents});
        if (facts) {
            out.facts = std::move(facts).value();
            out.syntax_errors += out.extents.broken_guests;
            return out;
        }
    }
    throw core::Cancelled("edit::read_definitions", "stopped while reading the edited file",
                          "none: the request was cancelled");
}

std::vector<Harm> harm(const Definitions& before, const std::vector<TextEdit>& edits,
                       const Definitions& after, Aim aim) {
    return Comparison(before, edits, after, aim).run();
}

std::vector<std::uint32_t> beside(const Definitions& before, std::uint32_t row) {
    const Span whole = before.extents.target.whole;
    const auto line = before.text.substr(0, whole.begin).rfind('\n') + 1; // npos + 1 is 0
    const auto end = std::min(before.text.find('\n', whole.end), before.text.size());
    std::vector<std::uint32_t> out;
    const auto& defs = before.facts.defs;
    for (std::uint32_t other = 0; other < defs.size(); ++other) {
        const Span at = defs.range[other].bytes;
        const bool around =
            at.begin <= whole.begin && whole.end <= at.end && !(at == defs.range[row].bytes);
        if (at.begin < end && at.end > line && !around && !goes_with(before, other, row)) {
            out.push_back(other);
        }
    }
    return out;
}

} // namespace ulsp::edit
