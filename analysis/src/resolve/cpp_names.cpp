#include "cpp_names.hpp"

#include "cpp_paths.hpp"
#include "engine/core/hash.hpp"
#include "file_record.hpp"
#include "file_set.hpp"
#include "imports.hpp"
#include "outcome.hpp"
#include "paths.hpp"

#include <algorithm>
#include <limits>
#include <ranges>
#include <string>

namespace ulsp::analysis::resolve {
namespace {

using extract::FileFacts;
using extract::Span;

/// The qualified name of the innermost namespace or class around each of `at`
/// (ascending offsets).
template <class At, class Offset>
std::vector<Sid> owners(StringPool& strings, const FileFacts& facts, const std::vector<At>& at,
                        Offset&& offset) {
    std::vector<Sid> out;
    out.reserve(at.size());
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    const auto& defs = facts.defs;
    for (const auto& item : at) {
        const std::uint32_t begin = offset(item);
        while (next < defs.size() && defs.range[next].bytes.begin < begin) {
            if (extract::owns_members(defs.kind[next])) {
                open.push_back(next);
            }
            ++next;
        }
        // A path's segments (`namespace a::b {`) share one range: the last is
        // the innermost, and stays on top.
        std::erase_if(open, [&](std::uint32_t d) { return defs.range[d].bytes.end <= begin; });
        out.push_back(strings.intern(open.empty() ? std::string_view{}
                                                  : facts.str(defs.qualified_name[open.back()])));
    }
    return out;
}

/// `Box<int>::get` written out for `int`, not `Box<T>::get` of any `T`: no
/// template parameter around it is among the arguments.
bool member_specialization(const FileFacts& facts, std::uint32_t def) {
    const auto whole = facts.str(facts.defs.qualified_name[def]);
    if (whole.find('<') == std::string_view::npos || !extract::cpp_out_of_line(facts.defs, def)) {
        return false;
    }
    const auto at = facts.defs.name_range[def].bytes.begin;
    const auto& hidden = facts.cpp->hidden;
    const auto words = cpp_names_in(whole);
    // Its template's parameters are the last names declared before it.
    for (auto row = std::ranges::upper_bound(hidden.at, at) - hidden.at.begin(); row > 0; --row) {
        const auto i = static_cast<std::size_t>(row - 1);
        if (hidden.scope_kind[i] != extract::CppScope::block || hidden.scope[i].end <= at) {
            break;
        }
        if (std::ranges::find(words, facts.str(hidden.name[i])) != words.end()) {
            return false;
        }
    }
    return true;
}

template <class Fn>
void each_name(StringPool& strings, FileId file, const FileRecord& record, Fn&& fn) {
    const auto& facts = record.surface();
    if (!c_family(facts.language)) {
        return;
    }
    const auto& own = *record.cpp_owners;
    const auto& aliases = *facts.namespace_aliases;
    for (std::uint32_t i = 0; i < aliases.size(); ++i) {
        fn(strings.intern(facts.str(aliases.name[i])),
           CppName{file, i, CppName::Kind::alias, own.aliases[i]});
    }
    const auto& usings = facts.cpp->usings;
    for (std::uint32_t i = 0; i < usings.size(); ++i) {
        const auto kind =
            usings.enumerators[i] != 0 ? CppName::Kind::using_enum : CppName::Kind::using_name;
        fn(strings.intern(cpp_last(facts.str(usings.path[i]))),
           CppName{file, i, kind, own.usings[i]});
    }
    const auto& hidden = facts.cpp->hidden;
    for (std::uint32_t i = 0; i < hidden.size(); ++i) {
        fn(strings.intern(facts.str(hidden.name[i])),
           CppName{file, i, CppName::Kind::hidden, own.hidden[i]});
    }
    for (std::uint32_t i = 0; i < facts.cpp->macro.size(); ++i) {
        fn(strings.intern(facts.str(facts.cpp->macro[i])),
           CppName{file, i, CppName::Kind::macro, 0});
    }
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto whole = facts.str(defs.qualified_name[d]);
        if (facts.quoted_at(defs.name_range[d].bytes.begin) != extract::kNone) {
            continue; // of `R"cpp(...)cpp"`
        }
        if ((extract::names_type(defs.kind[d]) && whole.ends_with('>')) ||
            member_specialization(facts, d)) {
            const auto plain = cpp_untemplated(whole);
            fn(strings.intern(cpp_last(plain)),
               CppName{file, d, CppName::Kind::specialization, strings.intern(plain)});
        }
    }
}

} // namespace

std::string_view cpp_last(std::string_view path) {
    const auto cut = path.rfind("::");
    return cut == std::string_view::npos ? path : path.substr(cut + 2);
}

CppOwners cpp_owners(StringPool& strings, const FileFacts& facts) {
    const auto begin = [](Span at) { return at.begin; };
    CppOwners out{
        .directives = owners(strings, facts, facts.namespace_directives->statement, begin),
        .aliases = owners(strings, facts, facts.namespace_aliases->statement, begin),
        .usings = owners(strings, facts, facts.cpp->usings.statement, begin),
        .hidden = owners(strings, facts, facts.cpp->hidden.at, [](std::uint32_t at) { return at; }),
        .around = {},
        .chain = {},
        .included_if = {},
    };
    // Branches of one `#if` touch: `#else` ends the one before it, and `#endif` is in none.
    const auto& branches = facts.cpp->conditionals;
    std::vector<std::uint32_t> open;
    for (std::uint32_t row = 0; row < branches.size(); ++row) {
        auto first = row;
        for (; !open.empty() && branches[open.back()].end <= branches[row].begin; open.pop_back()) {
            first = branches[open.back()].end == branches[row].begin ? out.chain[open.back()] : row;
        }
        out.around.push_back(open.empty() ? extract::kNone : open.back());
        out.chain.push_back(first);
        open.push_back(row);
    }
    // Both tables are in document order: a branch from before the line on holds it when the
    // one that reaches farthest does.
    std::uint32_t next = 0;
    std::uint32_t farthest = 0;
    for (const auto& range : facts.imports.range) {
        for (; next < branches.size() && branches[next].begin <= range.bytes.begin; ++next) {
            farthest = std::max(farthest, branches[next].end);
        }
        out.included_if.push_back(range.bytes.end <= farthest);
    }
    return out;
}

namespace {

using Place = std::tuple<CppName::Kind, FileId, Sid>;

constexpr FileId kLastFile = std::numeric_limits<FileId>::max();
constexpr Sid kLastOwner = std::numeric_limits<Sid>::max();

Place place(const CppName& e) {
    return {e.kind, e.file, e.owner};
}

std::span<const CppName> between(std::span<const CppName> all, const Place& first,
                                 const Place& last) {
    const auto from = std::ranges::lower_bound(all, first, {}, place);
    const auto to = std::ranges::upper_bound(from, all.end(), last, {}, place);
    return {from, to};
}

} // namespace

void CppNames::add(StringPool& strings, FileId file, const FileRecord& record) {
    each_name(strings, file, record, [&](Sid name, const CppName& entry) {
        auto& all = names_[name];
        all.insert(std::ranges::upper_bound(all, place(entry), {}, place), entry);
    });
}

void CppNames::remove(StringPool& strings, FileId file, const FileRecord& record) {
    each_name(strings, file, record, [&](Sid name, const CppName& entry) {
        const auto it = names_.find(name);
        if (it == names_.end()) {
            return;
        }
        const auto [from, to] = std::ranges::equal_range(it->second, place(entry), {}, place);
        it->second.erase(from, to);
        if (it->second.empty()) {
            names_.erase(it);
        }
    });
}

std::span<const CppName> CppNames::by_name(Sid name) const {
    const auto it = names_.find(name);
    return it == names_.end() ? std::span<const CppName>{} : std::span<const CppName>(it->second);
}

std::span<const CppName> CppNames::by_name(Sid name, CppName::Kind kind) const {
    return between(by_name(name), {kind, 0, 0}, {kind, kLastFile, kLastOwner});
}

std::span<const CppName> CppNames::by_name(Sid name, CppName::Kind kind, FileId file) const {
    return between(by_name(name), {kind, file, 0}, {kind, file, kLastOwner});
}

std::span<const CppName> CppNames::by_name(Sid name, CppName::Kind kind, FileId file,
                                           Sid owner) const {
    return between(by_name(name), {kind, file, owner}, {kind, file, owner});
}

namespace {

/// The type of each hidden name other files can ask for, with the conditions of
/// the `#if` branches it is in: one that enters a branch is another name.
std::vector<Sid> hidden_types(StringPool& strings, const FileFacts& facts) {
    const auto& hidden = facts.cpp->hidden;
    const auto& branches = facts.cpp->conditionals;
    std::vector<std::uint32_t> rows(hidden.size());
    std::ranges::iota_view all(std::uint32_t{0}, static_cast<std::uint32_t>(rows.size()));
    std::ranges::copy(all, rows.begin());
    std::ranges::stable_sort(rows, {}, [&](std::uint32_t row) { return hidden.at[row]; });
    std::vector<Sid> out(hidden.size());
    std::vector<std::size_t> open; // branches nest, and ascend as the rows do
    std::size_t next = 0;
    for (const auto row : rows) {
        const auto at = hidden.at[row];
        for (; next < branches.size() && branches[next].begin <= at; ++next) {
            open.push_back(next);
        }
        std::erase_if(open, [&](std::size_t b) { return branches[b].end <= at; });
        std::string text(facts.str(hidden.type[row]));
        for (const auto b : open) {
            text += '\x1f' + std::to_string(facts.cpp->condition[b]);
        }
        out[row] = strings.intern(text);
    }
    return out;
}

/// For each row of CppFacts::macro, how many includes and directives nobody can read are
/// above it: one of them may define the name too, or end what is said here.
std::vector<std::uint32_t> includes_above(const extract::FileFacts& facts) {
    const auto& cpp = *facts.cpp;
    std::vector<std::uint32_t> others;
    for (std::uint32_t row = 0; row < cpp.macro.size(); ++row) {
        if (cpp.macro_form[row] == extract::MacroForm::unread) {
            others.push_back(cpp.macro_at[row]);
        }
    }
    for (const auto& at : facts.imports.range) {
        others.push_back(at.bytes.begin);
    }
    std::ranges::sort(others);
    std::vector<std::uint32_t> out;
    out.reserve(cpp.macro.size());
    for (const auto at : cpp.macro_at) {
        out.push_back(
            static_cast<std::uint32_t>(std::ranges::lower_bound(others, at) - others.begin()));
    }
    return out;
}

/// What line `row` of CppFacts::macro does to its name and to what it is given.
std::string does(const extract::FileFacts& facts, std::uint32_t row) {
    const auto& cpp = *facts.cpp;
    auto out = ':' + std::to_string(static_cast<unsigned>(cpp.macro_form[row])) + ':' +
               std::to_string(cpp.macro_makes[row]);
    const auto rows = std::ranges::equal_range(cpp.handed.macro, row);
    for (auto at = rows.begin(); at != rows.end(); ++at) {
        const auto i = static_cast<std::size_t>(at - cpp.handed.macro.begin());
        out += ' ' + std::to_string(cpp.handed.argument[i]) + ' ' +
               std::string(facts.str(cpp.handed.to[i])) + ' ' + std::to_string(cpp.handed.index[i]);
    }
    return out;
}

} // namespace

std::vector<CppNameEntry> cpp_name_set(StringPool& strings, const FileRecord& record) {
    std::vector<CppNameEntry> out;
    const auto& facts = record.surface();
    if (!c_family(facts.language)) {
        return out;
    }
    const auto types = hidden_types(strings, facts);
    const auto above = includes_above(facts);
    FlatMap<Sid, unsigned> lines; // of each macro so far: their order decides what it is
    each_name(strings, 0, record, [&](Sid name, CppName entry) {
        if (entry.kind == CppName::Kind::hidden || entry.kind == CppName::Kind::macro ||
            entry.kind == CppName::Kind::specialization) {
            auto type = entry.kind == CppName::Kind::hidden ? types[entry.row] : Sid{};
            if (entry.kind == CppName::Kind::macro) {
                type = strings.intern(std::to_string(lines[name]++) + '/' +
                                      std::to_string(above[entry.row]) + does(facts, entry.row));
            }
            entry.row = 0; // the others are in include_signature(), order and all
            out.emplace_back(name, entry, type);
        }
    });
    std::ranges::sort(out);
    return out;
}

std::vector<std::string> includes_not_here(const FileRecord& record, const FileSet& files) {
    std::vector<std::string> out;
    const auto& facts = record.surface();
    for (const auto& written : facts.imports.spec) {
        const auto spec = facts.str(written);
        if (files.by_basename(paths::basename(spec)).empty()) {
            out.emplace_back(detail::system_header(spec) ? "<>" : spec);
        }
    }
    std::ranges::sort(out);
    out.erase(std::ranges::unique(out).begin(), out.end());
    return out;
}

std::uint64_t include_signature(const StringPool& strings, const FileRecord& record,
                                const FileSet& files) {
    const auto& facts = record.surface();
    const auto& owners = *record.cpp_owners;

    struct Event {
        std::uint32_t at;
        bool ordered;
        std::string text;
    };

    std::vector<Event> events;
    const auto add = [&](std::uint32_t at, bool ordered, std::string_view what, auto&&... parts) {
        std::string text(what);
        ((text += '\x1f', text += parts), ...);
        events.push_back({at, ordered, std::move(text)});
    };
    const auto kind = [](extract::CppScope scope) {
        return std::to_string(static_cast<unsigned>(scope));
    };
    for (std::size_t i = 0; i < facts.imports.size(); ++i) {
        const auto spec = facts.str(facts.imports.spec[i]);
        if (!files.by_basename(paths::basename(spec)).empty()) {
            add(facts.imports.range[i].bytes.begin, true, "include", spec);
        }
    }
    const auto& directives = *facts.namespace_directives;
    for (std::size_t i = 0; i < directives.size(); ++i) {
        add(directives.statement[i].begin, true, "directive", facts.str(directives.name[i]),
            kind(directives.scope_kind[i]), strings.str(owners.directives[i]));
    }
    const auto& aliases = *facts.namespace_aliases;
    for (std::size_t i = 0; i < aliases.size(); ++i) {
        const auto name = facts.str(aliases.name[i]);
        const bool ordered = !name.starts_with('<'); // a template's default is where it is
        add(aliases.statement[i].begin, ordered, "alias", name, facts.str(aliases.target[i]),
            kind(aliases.scope_kind[i]), strings.str(owners.aliases[i]));
    }
    const auto& usings = facts.cpp->usings;
    for (std::size_t i = 0; i < usings.size(); ++i) {
        add(usings.statement[i].begin, true, usings.enumerators[i] != 0 ? "enum" : "using",
            facts.str(usings.path[i]), kind(usings.scope_kind[i]), strings.str(owners.usings[i]));
    }
    // Where these come among the includes and the `#if`s decides what a name is after them;
    // for a `#define`, cpp_name_set() says it.
    const auto& cpp = *facts.cpp;
    for (std::size_t i = 0; i < cpp.macro.size(); ++i) {
        if (cpp.macro_form[i] == extract::MacroForm::undefined ||
            cpp.macro_form[i] == extract::MacroForm::unread) {
            add(cpp.macro_at[i], false, "#undef", facts.str(cpp.macro[i]));
        }
    }
    // Position decides nothing for these two: what they hold does.
    for (const auto row : facts.cpp->inline_namespaces) {
        add(facts.defs.range[row].bytes.begin, false, "inline",
            facts.str(facts.defs.qualified_name[row]));
    }
    for (std::size_t i = 0; i < facts.cpp->conditionals.size(); ++i) {
        const auto region = facts.cpp->conditionals[i];
        add(region.begin, false, "#if", std::to_string(facts.cpp->condition[i]));
        add(region.end, false, "#endif");
    }
    // What the regions hold, in one pass: both ascend, and regions nest.
    std::vector<Span> open;
    std::size_t region = 0;
    const auto& regions = facts.cpp->conditionals;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto at = facts.defs.range[d].bytes;
        for (; region < regions.size() && regions[region].begin <= at.begin; ++region) {
            open.push_back(regions[region]);
        }
        std::erase_if(open, [&](Span r) { return r.end <= at.begin; });
        if (const auto around =
                std::ranges::count_if(open, [&](Span r) { return at.end <= r.end; });
            around != 0) {
            add(at.begin, false, "guarded", facts.str(facts.defs.qualified_name[d]),
                std::to_string(around));
        }
    }
    std::ranges::stable_sort(events, {}, &Event::at);
    std::uint64_t names = 0;
    std::uint32_t next = 0;
    std::string all(facts.cpp->include_once ? "once" : "");
    all += facts.cpp_preproc_sensitive || facts.unparsed || facts.partial ? "?" : "";
    for (const auto& event : events) {
        while (next < facts.defs.size() && facts.defs.name_range[next].bytes.end <= event.at) {
            names = names * 31 + core::hash64(facts.str(facts.defs.qualified_name[next++]));
        }
        all += '\n';
        all += event.text;
        if (event.ordered) {
            all += '\x1f' + std::to_string(names);
        }
    }
    return core::hash64(all);
}

} // namespace ulsp::analysis::resolve
