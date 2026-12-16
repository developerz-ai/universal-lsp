#include "cpp_names.hpp"

#include "cpp_paths.hpp"
#include "engine/core/hash.hpp"
#include "file_record.hpp"
#include "file_set.hpp"
#include "paths.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::FileFacts;
using extract::Span;

bool scope_kind(DefKind kind) {
    return kind == DefKind::module || kind == DefKind::class_ || kind == DefKind::interface ||
           kind == DefKind::type;
}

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
            if (scope_kind(defs.kind[next])) {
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

template <class Fn>
void each_name(StringPool& strings, FileId file, const FileRecord& record, Fn&& fn) {
    const auto& facts = record.surface();
    if (facts.language != "cpp") {
        return;
    }
    const auto& own = *record.cpp_owners;
    const auto& aliases = facts.namespace_aliases;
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
        if (defs.kind[d] == extract::DefKind::class_ && whole.ends_with('>')) {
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
    return {
        .directives = owners(strings, facts, facts.namespace_directives.statement, begin),
        .aliases = owners(strings, facts, facts.namespace_aliases.statement, begin),
        .usings = owners(strings, facts, facts.cpp->usings.statement, begin),
        .hidden = owners(strings, facts, facts.cpp->hidden.at, [](std::uint32_t at) { return at; }),
    };
}

void CppNames::add(StringPool& strings, FileId file, const FileRecord& record) {
    each_name(strings, file, record,
              [&](Sid name, const CppName& entry) { names_[name].push_back(entry); });
}

void CppNames::remove(StringPool& strings, FileId file, const FileRecord& record) {
    each_name(strings, file, record, [&](Sid name, const CppName&) {
        if (const auto it = names_.find(name); it != names_.end()) {
            std::erase_if(it->second, [&](const CppName& e) { return e.file == file; });
            if (it->second.empty()) {
                names_.erase(it);
            }
        }
    });
}

std::span<const CppName> CppNames::by_name(Sid name) const {
    const auto it = names_.find(name);
    return it == names_.end() ? std::span<const CppName>{} : std::span<const CppName>(it->second);
}

std::vector<CppNameEntry> cpp_name_set(StringPool& strings, const FileRecord& record) {
    std::vector<CppNameEntry> out;
    const auto& facts = record.surface();
    each_name(strings, 0, record, [&](Sid name, CppName entry) {
        if (entry.kind == CppName::Kind::hidden || entry.kind == CppName::Kind::macro ||
            entry.kind == CppName::Kind::specialization) {
            const auto type = entry.kind == CppName::Kind::hidden
                                  ? strings.intern(facts.str(facts.cpp->hidden.type[entry.row]))
                                  : Sid{};
            entry.row = 0; // the others are in include_signature(), order and all
            out.emplace_back(name, entry, type);
        }
    });
    std::ranges::sort(out);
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
    const auto& directives = facts.namespace_directives;
    for (std::size_t i = 0; i < directives.size(); ++i) {
        add(directives.statement[i].begin, true, "directive", facts.str(directives.name[i]),
            kind(directives.scope_kind[i]), strings.str(owners.directives[i]));
    }
    const auto& aliases = facts.namespace_aliases;
    for (std::size_t i = 0; i < aliases.size(); ++i) {
        add(aliases.statement[i].begin, true, "alias", facts.str(aliases.name[i]),
            facts.str(aliases.target[i]), kind(aliases.scope_kind[i]),
            strings.str(owners.aliases[i]));
    }
    const auto& usings = facts.cpp->usings;
    for (std::size_t i = 0; i < usings.size(); ++i) {
        add(usings.statement[i].begin, true, usings.enumerators[i] != 0 ? "enum" : "using",
            facts.str(usings.path[i]), kind(usings.scope_kind[i]), strings.str(owners.usings[i]));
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
