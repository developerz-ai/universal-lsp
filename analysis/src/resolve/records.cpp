#include "records.hpp"

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/family.hpp"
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
    auto keyword = defs.keyword_parameters.begin();
    for (std::uint32_t d = 0; d < r.def_name.size(); ++d) {
        const bool accepts_keyword = keyword != defs.keyword_parameters.end() && *keyword == d;
        out.emplace_back(
            r.def_name[d], r.def_qname[d], defs.kind[d], r.def_type[d], accepts_keyword,
            (r.language == "java" || r.language == "csharp") && r.is_static(d),
            !r.header && defs.visibility[d] == extract::Visibility::file,
            r.surface().static_parameters(d),
            r.language == "java" ? defs.visibility[d] : extract::Visibility::unspecified);
        keyword += accepts_keyword;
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
    r.implicit_self = rules.receivers.implicit_self;
    r.directory_package = rules.receivers.directory_package;
    r.members_only = rules.receivers.members_only;
    r.header = paths::c_header(path);
    r.source = std::move(facts);
    r.package = ws.strings.intern(r.surface().package);
    const auto& defs = r.surface().defs;
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    std::vector<std::pair<Sid, std::uint32_t>> exports;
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

    // Determine if this is a C/C++ translation unit root (main .cpp file, not a header)
    // Headers (.h, .hpp, .hxx) are not TU roots; source files (.cpp, .cc, .cxx, .c) are
    if (r.language == "cpp" || r.language == "c") {
        std::string_view p = path;
        auto dot = p.rfind('.');
        if (dot != std::string_view::npos) {
            std::string_view ext = p.substr(dot + 1);
            if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "c" || ext == "C") {
                r.is_tu_root = true;
            }
        }
    }

    // Populate C++ namespace constructs
    const auto& sf = r.surface();
    // Namespace aliases
    for (std::size_t i = 0; i < sf.namespace_aliases.alias_name.size(); ++i) {
        r.namespace_alias_name.push_back(
            ws.strings.intern(sf.str(sf.namespace_aliases.alias_name[i])));
        r.namespace_alias_target.push_back(
            ws.strings.intern(sf.str(sf.namespace_aliases.target_namespace[i])));
        r.namespace_alias_range.push_back(sf.namespace_aliases.range[i]);
    }
    // Inline namespaces
    for (std::size_t i = 0; i < sf.inline_namespaces.namespace_name.size(); ++i) {
        r.inline_namespace_name.push_back(
            ws.strings.intern(sf.str(sf.inline_namespaces.namespace_name[i])));
        r.inline_namespace_inline_keyword.push_back(
            ws.strings.intern(sf.str(sf.inline_namespaces.inline_keyword[i])));
        r.inline_namespace_range.push_back(sf.inline_namespaces.range[i]);
    }
    // Using enums
    for (std::size_t i = 0; i < sf.using_enums.enum_name.size(); ++i) {
        r.using_enum_name.push_back(ws.strings.intern(sf.str(sf.using_enums.enum_name[i])));
        r.using_enum_range.push_back(sf.using_enums.range[i]);
        r.using_enum_scope.push_back(sf.using_enums.scope_def[i]);
    }
    // Class-scope using declarations
    for (std::size_t i = 0; i < sf.class_scope_using.target_name.size(); ++i) {
        r.class_using_target.push_back(
            ws.strings.intern(sf.str(sf.class_scope_using.target_name[i])));
        r.class_using_range.push_back(sf.class_scope_using.range[i]);
        r.class_using_scope.push_back(sf.class_scope_using.scope_def[i]);
    }
    // Block-scope using directives/declarations
    for (std::size_t i = 0; i < sf.block_scope_usings.scope.size(); ++i) {
        r.block_using_scope.push_back(sf.block_scope_usings.scope[i]);
        r.block_using_namespace.push_back(
            ws.strings.intern(sf.str(sf.block_scope_usings.name_space[i])));
        r.block_using_statement.push_back(sf.block_scope_usings.statement[i]);
        r.block_using_is_decl.push_back(sf.block_scope_usings.is_declaration[i]);
    }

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
    std::vector<std::uint32_t> positions(facts.defs.size());
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto owner = refs.enclosing[r];
        if (refs.context[r] == extract::RefContext::inherit && owner != kNone) {
            out.emplace_back(facts.str(facts.defs.name[owner]), facts.str(refs.name[r]),
                             facts.str(facts.defs.qualified_name[owner]),
                             facts.str(refs.receiver[r]), positions[owner]++);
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
