#include "records.hpp"

#include "analysis/parse/language_registry.hpp"
#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::kNone;

const extract::ExtractionRules& rules_of(std::string_view lang,
                                         const parse::LanguageRegistry* registry) {
    static const extract::ExtractionRules none;
    const auto* language =
        (registry != nullptr ? registry : &parse::LanguageRegistry::builtin())->find(lang);
    return language == nullptr ? none : language->rules();
}

// The modifier another file's lookup of `def` asks for, where there is one.
static bool decides_lookups(const FileRecord& r, std::uint32_t def) {
    if (r.language == "rust") { // a path through it reads its file, or its items; an
        return rust_out_of_line(r, def) || r.rust_conditional(def); // `#[cfg]` doubts it
    }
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
    const auto entry = [&](std::uint32_t d, Sid name, Sid qname) {
        out.emplace_back(name, qname, defs.kind[d], r.def_type[d], decides_lookups(r, d),
                         defs.visibility[d] == extract::Visibility::file,
                         r.surface().static_parameters(d), defs.visibility[d], r.script, takes[d]);
    };
    for (std::uint32_t d = 0; d < r.def_name.size(); ++d) {
        entry(d, r.def_name[d], r.def_qname[d]);
    }
    for (const auto& f : r.folded) { // who asked for it in another case
        entry(f.def, f.name, f.qname);
    }
    std::ranges::sort(out);
    return out;
}

std::vector<FileRecord::MacroBlock> rust_macro_blocks(StringPool& strings,
                                                      const extract::FileFacts& facts) {
    std::vector<FileRecord::MacroBlock> out;
    for (std::size_t i = 0; i < facts.macro_blocks.size(); ++i) {
        const auto span = facts.macro_blocks[i];
        if (out.empty() || out.back().span != span) {
            out.push_back({.span = span, .opaque = false, .standard = {}});
        }
        auto& block = out.back();
        const auto name = facts.str(facts.macro_names[i]);
        if (name.empty()) {
            block.opaque = true;
        } else {
            block.standard.push_back(strings.intern(name));
        }
    }
    return out;
}

FileRecord build_record(Workspace& ws, std::shared_ptr<const FactsSource> facts,
                        std::string_view path) {
    FileRecord r;
    r.live = true;
    r.language = facts->surface().language;
    r.family = ws.strings.intern(family(r.language));
    const auto& rules = rules_of(r.language, ws.registry);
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
        if (defs.parent[d] == kNone && !rust_associated(r, d)) {
            exports.emplace_back(name, d);
        }
        if (r.language == "php" && defs.kind[d] == extract::DefKind::function) {
            const auto folded_name = ws.strings.intern(php_folded(r.surface().str(defs.name[d])));
            const auto folded_qname =
                ws.strings.intern(php_folded(r.surface().str(defs.qualified_name[d])));
            if (folded_name != name || folded_qname != r.def_qname.back()) {
                r.folded.push_back({d, folded_name, folded_qname});
            }
            if (folded_name != name) {
                by_name.emplace_back(folded_name, d);
            }
        }
    }
    r.by_name = Index(std::move(by_name));
    r.exports = Index(std::move(exports));
    if (r.language == "rust") {
        std::vector<std::pair<Sid, std::uint32_t>> qualified;
        qualified.reserve(defs.size());
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            qualified.emplace_back(r.def_qname[d], d);
        }
        r.rust_qualified = Index(std::move(qualified));
        r.macro_blocks = rust_macro_blocks(ws.strings, r.surface());
    }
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
    // Of one name, those of one scope together: Lookup::bindings_around.
    std::ranges::stable_sort(bindings, {}, [&b](const auto& row) { return b.scope[row.second]; });
    r.bindings = Index(std::move(bindings));
    std::vector<std::pair<Sid, std::uint32_t>> bases;
    std::vector<std::pair<Sid, std::uint32_t>> extends;
    const auto& refs = r.surface().refs;
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.context[i] != extract::RefContext::inherit) {
            continue;
        }
        if (refs.enclosing[i] != kNone) {
            bases.emplace_back(refs.enclosing[i], i);
        } else if (refs.singleton[i] != 0) {
            if (const auto around = definition_at(r.surface(), refs.range[i].bytes.begin);
                around != kNone) {
                extends.emplace_back(around, i);
            }
        }
    }
    r.bases = Index(std::move(bases));
    r.extends = Index(std::move(extends));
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

std::vector<std::string_view> python_members(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    std::vector<std::string_view> out;
    for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
        if (im.exported_names[k].length != 0) {
            out.push_back(facts.str(im.exported_names[k]));
        } else if (facts.str(im.bound_names[k]) == "*") {
            out.emplace_back("*");
        }
    }
    return out;
}

std::string_view exported_name(const extract::FileFacts& facts, std::uint32_t i,
                               std::string_view bound) {
    const auto& im = facts.imports;
    for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
        if (facts.str(im.bound_names[k]) == bound) {
            return facts.str(im.exported_names[k]);
        }
    }
    return {};
}

std::uint32_t definition_at(const extract::FileFacts& facts, std::uint32_t at) {
    const auto& defs = facts.defs;
    const auto next = std::ranges::upper_bound(
        defs.range, at, {}, [](const extract::Range& r) { return r.bytes.begin; });
    auto d = next == defs.range.begin() ? kNone
                                        : static_cast<std::uint32_t>(next - defs.range.begin() - 1);
    while (d != kNone && defs.range[d].bytes.end <= at) {
        d = defs.parent[d];
    }
    return d;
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
                             facts.str(refs.receiver[r]), positions[owner]++, refs.guarded[r] != 0);
        } else if (refs.context[r] == extract::RefContext::inherit && ruby) {
            // `extend M` is credited to no class, but its readers are the
            // class's around it (Lookup::ruby_extended); `other.extend M` no class's.
            // Its qualified name tells `A::C`'s from `B::C`'s.
            const auto around =
                refs.singleton[r] != 0 ? definition_at(facts, refs.range[r].bytes.begin) : kNone;
            const auto name = [&](const auto& names) {
                return around == kNone ? std::string_view{} : facts.str(names[around]);
            };
            out.emplace_back(name(facts.defs.name), facts.str(refs.name[r]),
                             name(facts.defs.qualified_name), facts.str(refs.receiver[r]),
                             unnamed++, refs.guarded[r] != 0);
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

std::vector<ImportBinding> import_bindings(const extract::FileFacts& facts) {
    std::vector<ImportBinding> out;
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const auto first = facts.imports.first_bound[i];
        for (std::uint32_t k = 0; k < facts.imports.bound_count[i]; ++k) {
            const auto b = facts.str(facts.imports.bound_names[first + k]);
            out.emplace_back(b, facts.str(facts.imports.spec[i]), exported_name(facts, i, b),
                             facts.imports.bound_visible[first + k].empty());
        }
    }
    std::ranges::sort(out);
    return out;
}

} // namespace ulsp::analysis::resolve
