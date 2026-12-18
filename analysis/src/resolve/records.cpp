#include "records.hpp"

#include "analysis/parse/language_registry.hpp"
#include "cpp_paths.hpp"
#include "engine/core/hash.hpp"
#include "file_set.hpp"
#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::kNone;
using extract::Span;

const extract::ExtractionRules& rules_of(std::string_view lang) {
    static const extract::ExtractionRules none;
    const auto* language = parse::LanguageRegistry::builtin().find(lang);
    return language == nullptr ? none : language->rules();
}

// The modifier another file's lookup of `def` asks for, where there is one.
static bool decides_lookups(const FileRecord& r, std::uint32_t def) {
    if (r.language == "php") {
        return (r.surface().defs.modifiers[def] & extract::modifier::final_) != 0;
    }
    return (r.language == "java" || r.language == "csharp" || r.language == "ruby") &&
           r.is_static(def);
}

std::vector<Entry> entries(const FileRecord& r) {
    std::vector<Entry> out;
    out.reserve(r.def_name.size());
    const auto& defs = r.surface().defs;
    const auto& arity = r.surface().cpp->arity;
    std::vector<std::uint64_t> takes(r.def_name.size());
    for (std::size_t f = 0; f < arity.function.size(); ++f) {
        // A default is also read from a scope a syntax error put it in.
        const bool errors = arity.least[f] != arity.most[f] && r.surface().syntax_errors;
        takes[arity.function[f]] =
            std::uint64_t{arity.parameters[f]} << 32U | std::uint64_t{arity.shape[f]} << 17U |
            (errors ? 1U << 16U : 0U) | (arity.least[f] + 1U) << 8U | arity.most[f];
    }
    for (std::uint32_t d = 0; d < r.def_name.size(); ++d) {
        out.emplace_back(r.def_name[d], r.def_qname[d], defs.kind[d], r.def_type[d],
                         decides_lookups(r, d), defs.visibility[d] == extract::Visibility::file,
                         r.surface().static_parameters(d), defs.visibility[d], r.script, takes[d]);
    }
    std::ranges::sort(out);
    return out;
}

FileRecord build_record(Workspace& ws, std::shared_ptr<const FactsSource> facts,
                        std::string_view path) {
    FileRecord r;
    r.live = true;
    r.language = facts->surface().language;
    r.family = ws.strings.intern(family(r.language));
    const auto& rules = rules_of(r.language);
    r.sep = rules.qualifier;
    r.setter_suffix = rules.setter_suffix;
    r.implicit_self = rules.receivers.implicit_self;
    r.directory_package = rules.receivers.directory_package;
    r.members_only = rules.receivers.members_only;
    r.unseen_names = rules.receivers.unseen_names;
    r.script = r.unseen_names == extract::UnseenNames::es_module &&
               facts->surface().imports.size() == 0 &&
               std::ranges::none_of(facts->surface().defs.modifiers, [](std::uint16_t m) {
                   return (m & extract::modifier::exported) != 0;
               });
    r.header = paths::c_header(path);
    r.source = std::move(facts);
    r.package = ws.strings.intern(r.surface().package);
    const auto& defs = r.surface().defs;
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    std::vector<std::pair<Sid, std::uint32_t>> exports;
    if (r.language == "ruby") {
        const auto& refs = r.surface().refs;
        for (std::uint32_t i = 0; i < refs.size(); ++i) {
            if (refs.context[i] == extract::RefContext::inherit) {
                r.mixins.emplace_back(ws.strings.intern(r.surface().str(refs.name[i])), i);
            }
        }
    }
    r.def_name.reserve(defs.size());
    r.def_qname.reserve(defs.size());
    r.def_type.reserve(defs.size());
    by_name.reserve(defs.size());
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto name = ws.strings.intern(r.surface().str(defs.name[d]));
        r.def_name.push_back(name);
        r.def_qname.push_back(ws.strings.intern(r.surface().str(defs.qualified_name[d])));
        r.def_type.push_back(ws.strings.intern(r.surface().str(defs.type[d])));
        by_name.emplace_back(name, d);
        if (defs.parent[d] == kNone) {
            exports.emplace_back(name, d);
        }
    }
    r.by_name = Index(std::move(by_name));
    r.exports = Index(std::move(exports));
    r.reexports =
        std::ranges::any_of(r.surface().imports.reexport, [](std::uint8_t x) { return x != 0; });
    if (r.language == "cpp" || r.language == "c") {
        r.cpp_owners.edit() = cpp_owners(ws.strings, r.surface());
    }
    const auto& b = r.surface().bindings;
    std::vector<std::pair<Sid, std::uint32_t>> bindings;
    bindings.reserve(b.size());
    for (std::uint32_t i = 0; i < b.size(); ++i) {
        bindings.emplace_back(ws.strings.intern(r.surface().str(b.name[i])), i);
    }
    r.bindings = Index(std::move(bindings));
    std::vector<std::pair<Sid, std::uint32_t>> bases;
    const auto& refs = r.surface().refs;
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.context[i] == extract::RefContext::inherit && refs.enclosing[i] != kNone) {
            bases.emplace_back(refs.enclosing[i], i);
        }
    }
    r.bases = Index(std::move(bases));
    return r;
}

std::vector<std::string_view> bound_names(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    std::vector<std::string_view> bound;
    for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
        bound.push_back(facts.str(im.bound_names[im.first_bound[i] + k]));
    }
    return bound;
}

std::vector<BaseEntry> inheritance(const extract::FileFacts& facts) {
    std::vector<BaseEntry> out;
    const auto& refs = facts.refs;
    const bool ruby = facts.language == "ruby";
    std::uint32_t unnamed = 0; // Ruby: what a class with no name includes
    std::vector<std::uint32_t> positions(facts.defs.size());
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto owner = refs.enclosing[r];
        if (refs.context[r] == extract::RefContext::inherit && owner != kNone) {
            out.emplace_back(facts.str(facts.defs.name[owner]), facts.str(refs.name[r]),
                             facts.str(facts.defs.qualified_name[owner]),
                             facts.str(refs.receiver[r]), positions[owner]++);
        } else if (refs.context[r] == extract::RefContext::inherit && ruby) {
            out.emplace_back(std::string{}, facts.str(refs.name[r]), std::string{},
                             facts.str(refs.receiver[r]), unnamed++);
        }
    }
    std::ranges::sort(out);
    return out;
}

std::vector<KeywordParameter> keyword_parameters(const extract::FileFacts& facts) {
    std::vector<KeywordParameter> out;
    const auto& p = facts.params;
    for (std::uint32_t k = 0; k < p.size(); ++k) {
        if (p.keyword[k] != 0) {
            out.emplace_back(facts.str(facts.defs.qualified_name[p.owner[k]]), facts.str(p.name[k]),
                             k);
        }
    }
    std::ranges::sort(out);
    return out;
}

std::vector<std::pair<std::string, std::string>> import_bindings(const extract::FileFacts& facts) {
    std::vector<std::pair<std::string, std::string>> out;
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        for (const auto b : bound_names(facts, i)) {
            out.emplace_back(b, facts.str(facts.imports.spec[i]));
        }
    }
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
    for (std::size_t i = 0; i < facts.cpp->template_definition.size(); ++i) {
        const auto row = facts.cpp->template_definition[i];
        add(facts.defs.range[row].bytes.begin, false, "template",
            facts.str(facts.defs.qualified_name[row]), facts.str(facts.cpp->template_kinds[i]));
    }
    for (std::size_t i = 0; i < facts.cpp->template_default_owner.size(); ++i) {
        const auto row = facts.cpp->template_definition[facts.cpp->template_default_owner[i]];
        add(facts.defs.range[row].bytes.begin, false, "template default",
            facts.str(facts.defs.qualified_name[row]),
            std::to_string(facts.cpp->template_default_parameter[i]),
            facts.str(facts.cpp->template_default_type[i]));
    }
    for (std::size_t i = 0; i < facts.cpp->template_parameter_owner.size(); ++i) {
        const auto row = facts.cpp->template_definition[facts.cpp->template_parameter_owner[i]];
        add(facts.defs.range[row].bytes.begin, false, "template parameter",
            facts.str(facts.defs.qualified_name[row]),
            std::to_string(facts.cpp->template_parameter_index[i]),
            facts.str(facts.cpp->template_parameter_name[i]));
    }
    for (std::size_t i = 0; i < facts.cpp->member_alias_owner.size(); ++i) {
        const auto row = facts.cpp->member_alias_owner[i];
        add(facts.defs.range[row].bytes.begin, false, "member alias",
            facts.str(facts.defs.qualified_name[row]), facts.str(facts.cpp->member_alias_name[i]),
            facts.str(facts.cpp->member_alias_target[i]));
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
