#include "records.hpp"

#include "analysis/parse/language_registry.hpp"
#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::kNone;

const extract::ExtractionRules& rules_of(std::string_view lang) {
    static const extract::ExtractionRules none;
    const auto* language = parse::LanguageRegistry::builtin().find(lang);
    return language == nullptr ? none : language->rules();
}

std::vector<Entry> entries(const FileRecord& r) {
    std::vector<Entry> out;
    out.reserve(r.def_name.size());
    const auto& defs = r.surface().defs;
    const auto& arity = r.surface().cpp->arity;
    std::vector<std::uint16_t> takes(r.def_name.size());
    for (std::size_t f = 0; f < arity.function.size(); ++f) {
        takes[arity.function[f]] =
            static_cast<std::uint16_t>((arity.least[f] + 1U) << 8U | arity.most[f]);
    }
    for (std::uint32_t d = 0; d < r.def_name.size(); ++d) {
        out.emplace_back(r.def_name[d], r.def_qname[d], defs.kind[d], r.def_type[d],
                         (r.language == "java" || r.language == "csharp") && r.is_static(d),
                         defs.visibility[d] == extract::Visibility::file,
                         r.surface().static_parameters(d),
                         r.language == "java" || defs.visibility[d] == extract::Visibility::global
                             ? defs.visibility[d]
                             : extract::Visibility::unspecified,
                         r.script, takes[d]);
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

} // namespace ulsp::analysis::resolve
