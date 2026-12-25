#include "records.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/parse/language_registry.hpp"
#include "cpp_names.hpp"
#include "paths.hpp"
#include "quoted_programs.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string_view>

namespace ulsp::analysis::resolve {

using extract::kNone;

const extract::ExtractionRules& rules_of(const Workspace& ws, std::string_view lang) {
    static const extract::ExtractionRules none;
    const auto* language = ws.languages.find(lang);
    return language == nullptr ? none : language->rules();
}

/// What another file's lookup reads of `def` beside its name, kind and type: modifiers,
/// and whether a Rust module is a file.
static std::uint32_t read_elsewhere(const FileRecord& r, std::uint32_t def) {
    namespace m = extract::modifier;
    constexpr std::uint32_t read = m::static_ | m::final_ | m::handed | m::inert | m::virtual_ |
                                   m::abstract_ | m::override_ | m::getter;
    constexpr std::uint32_t read_of_rust = read | m::conditional | m::exported | m::given;
    // Past every modifier, and in the 32 bits returned.
    static_assert(m::last + 1U < 32U);
    constexpr std::uint32_t out_of_line = 1U << (m::last + 1U);
    const std::uint32_t modifiers = r.surface().defs.modifiers[def];
    if (r.language != "rust") {
        return modifiers & read;
    }
    return (modifiers & read_of_rust) | (rust_out_of_line(r, def) ? out_of_line : 0U);
}

/// What is around `def`, outermost last: a value for the kinds and visibilities.
static std::uint64_t around(const extract::Defs& defs, std::uint32_t def) {
    constexpr std::uint64_t fnv_prime = 1099511628211ULL;
    std::uint64_t out = 0;
    for (auto p = defs.parent[def]; p != kNone; p = defs.parent[p]) {
        const auto level = (static_cast<std::uint64_t>(defs.kind[p]) << 8U |
                            static_cast<std::uint64_t>(defs.visibility[p])) +
                           1U; // one more level is another value, whatever it is
        out = (out ^ level) * fnv_prime;
    }
    return out;
}

/// `Base as B`: what a file calls B its module calls Base. `class C(B)` is built on that.
static std::multimap<std::string_view, std::string_view>
renamed_imports(const extract::FileFacts& facts) {
    std::multimap<std::string_view, std::string_view> out;
    const auto& im = facts.imports;
    for (std::size_t k = 0; k < im.exported_names.size(); ++k) {
        const auto there = facts.str(im.exported_names[k]);
        const auto here = facts.str(im.bound_names[k]);
        if (!there.empty() && there != here) {
            out.emplace(here, there);
        }
    }
    return out;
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
    for (std::uint32_t d = 0; r.language == "c" && d < defs.size(); ++d) {
        if (extract::names_type(defs.kind[d])) {
            const auto named = c_names(r.surface(), d);
            takes[d] = (named.tag ? 1U : 0U) | (named.ordinary ? 2U : 0U);
            if (const auto held = c_struct_in(r.surface(), d)) {
                // `T`'s type names the struct; of two called that, this is the one.
                takes[d] |= (std::uint64_t{defs.ordinal[*held]} + 1U) << 2U;
            }
        }
    }
    for (std::uint32_t d = 0; r.language == "go" && d < defs.size(); ++d) {
        // What an interface asks for: a method more, and a type has not all of them.
        if (const auto p = defs.parent[d];
            p != kNone && defs.kind[p] == extract::DefKind::interface) {
            takes[p] =
                (takes[p] + std::hash<std::string_view>{}(r.surface().str(defs.name[d]))) * 31U +
                std::hash<std::string_view>{}(r.surface().parameters_of(d));
        }
    }
    const auto& given = *r.surface().given;
    for (std::uint32_t d = 0; given.size() != 0 && d < defs.size(); ++d) {
        // Which macros say whether it is there.
        for (auto call = given.around(defs.name_range[d].bytes.begin); call != kNone;
             call = given.outer[call]) {
            takes[d] =
                takes[d] * 31U + std::hash<std::string_view>{}(r.surface().str(given.macro[call]));
        }
    }
    const auto& tests = r.surface().tests;
    for (std::uint32_t t = 0; t < tests.size(); ++t) {
        if (extract::provides(tests.kind[t]) && tests.def[t] != kNone) {
            // Whether a framework hands it to anybody, and by which name.
            takes[tests.def[t]] =
                std::hash<std::string_view>{}(r.surface().str(tests.name[t])) | 1U;
        }
    }
    const bool cpp = r.language == "cpp";
    const auto entry = [&](std::uint32_t d, Sid name, Sid qname) {
        // Which block of a C++ namespace is which, nobody asks (entries_seen).
        const bool block = cpp && defs.kind[d] == extract::DefKind::module;
        out.emplace_back(name, qname, defs.kind[d], r.def_type[d], read_elsewhere(r, d),
                         defs.visibility[d] == extract::Visibility::file,
                         r.surface().called_with(d), defs.visibility[d], r.script, takes[d],
                         (defs.modifiers[d] & extract::modifier::receiver) != 0,
                         r.surface().receiver_of(d), block ? 0U : defs.ordinal[d], around(defs, d));
    };
    const auto titles = extract::titled_tests(r.surface()); // names to nobody
    for (std::uint32_t d = 0; d < r.def_name.size(); ++d) {
        // Else no other file asks for it.
        if (!r.is_confined(d) && !std::ranges::binary_search(titles, d)) {
            entry(d, r.def_name[d], r.def_qname[d]);
        }
    }
    for (const auto& f : r.folded) { // who asked for it in another case
        entry(f.def, f.name, f.qname);
    }
    for (const auto& [def, name] : r.provided_as) {
        entry(def, name, name);
    }
    std::ranges::sort(out);
    return out;
}

/// FileRecord::macro_blocks of a Rust file's facts.
static std::vector<FileRecord::MacroBlock> rust_macro_blocks(StringPool& strings,
                                                             const extract::FileFacts& facts) {
    std::vector<FileRecord::MacroBlock> out;
    for (std::size_t i = 0; i < facts.macro_blocks.size(); ++i) {
        const auto span = facts.macro_blocks[i];
        if (out.empty() || out.back().span != span) {
            out.push_back({.span = span, .opaque = false, .calls = {}});
        }
        auto& block = out.back();
        const auto name = facts.str(facts.macro_names[i]);
        if (name.empty()) {
            block.opaque = true;
        } else {
            block.calls.push_back(strings.intern(name));
        }
    }
    return out;
}

FileRecord build_record(Workspace& ws, std::shared_ptr<const FactsSource> facts,
                        std::string_view path) {
    FileRecord r;
    r.live = true;
    r.language = program_of(facts->surface().language);
    r.family = ws.strings.intern(ws.languages.family(r.language));
    const auto& rules = rules_of(ws, r.language);
    const auto* language = ws.languages.find(r.language);
    const auto* typed = language == nullptr ? nullptr : language->type_rules();
    r.type_rules = typed == nullptr ? nullptr : &typed->rules();
    r.sep = rules.qualifier;
    r.module_sep = rules.joint(extract::DefKind::module);
    r.setter_suffix = rules.setter_suffix;
    r.implicit_self = rules.receivers.implicit_self;
    r.directory_package = rules.receivers.directory_package;
    r.members_only = rules.receivers.members_only;
    r.callable_fields = rules.receivers.callable_fields;
    r.globals = rules.receivers.globals;
    r.constructors_as_type = std::ranges::find(rules.receivers.constructors, "@type") !=
                             rules.receivers.constructors.end();
    r.unseen_names = rules.receivers.unseen_names;
    r.elsewhere = &rules.receivers.elsewhere;
    if (r.language == "ruby") {
        ws.autoload.set_rules(ws.languages.find(r.language)->spec().autoload);
    }
    r.script = r.unseen_names == extract::UnseenNames::es_module && facts->surface().is_script();
    r.header = paths::c_header(path);
    r.source = std::move(facts);
    r.package = ws.strings.intern(r.surface().package);
    if (const auto held = file_class(r, path); !held.empty()) {
        r.file_class = ws.strings.intern(held);
    }
    const auto& defs = r.surface().defs;
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    std::vector<std::pair<Sid, std::uint32_t>> exports;
    if (r.language == "ruby" || r.language == "python") {
        const auto& refs = r.surface().refs;
        const auto renamed = renamed_imports(r.surface());
        for (std::uint32_t i = 0; i < refs.size(); ++i) {
            if (refs.context[i] != extract::RefContext::inherit ||
                r.surface().quoted_at(refs.range[i].bytes.begin) != kNone) {
                continue;
            }
            const auto written = r.surface().str(refs.name[i]);
            r.mixins.emplace_back(ws.strings.intern(written), BaseRow{i});
            const auto [first, last] = renamed.equal_range(written);
            for (auto it = first; it != last; ++it) {
                r.mixins.emplace_back(ws.strings.intern(it->second), BaseRow{i});
            }
            if (r.language == "python") {
                continue; // a class has one body
            }
            if (const auto holder = ruby_holder(r.surface(), i); !holder.empty()) {
                r.mixed_into.emplace_back(ws.strings.intern(holder), BaseRow{i});
            }
        }
    }
    r.def_name.reserve(defs.size());
    r.def_qname.reserve(defs.size());
    r.def_type.reserve(defs.size());
    by_name.reserve(defs.size());
    const auto titles = extract::titled_tests(r.surface()); // names to nobody
    std::vector<std::pair<Sid, std::uint32_t>> quoted;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto name = ws.strings.intern(r.surface().str(defs.name[d]));
        r.def_name.push_back(name);
        r.def_qname.push_back(ws.strings.intern(r.surface().str(defs.qualified_name[d])));
        r.def_type.push_back(ws.strings.intern(r.surface().str(defs.type[d])));
        if (r.surface().quoted_at(defs.name_range[d].bytes.begin) != kNone) {
            quoted.emplace_back(name, d);
            continue;
        }
        if (std::ranges::binary_search(titles, d)) {
            continue;
        }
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
    const auto& tests = r.surface().tests;
    for (std::uint32_t t = 0; t < tests.size(); ++t) {
        const auto def = tests.def[t];
        if (!extract::provides(tests.kind[t]) || def == kNone) {
            continue;
        }
        if (const auto as = ws.strings.intern(r.surface().str(tests.name[t]));
            as != r.def_name[def]) {
            r.provided_as.emplace_back(def, as);
        }
        if (tests.kind[t] == extract::TestKind::everywhere) {
            r.provided_as.emplace_back(def, ws.strings.intern(kEverywhere));
        }
    }
    r.by_name = Index(std::move(by_name));
    if (!quoted.empty()) {
        r.quoted.edit() = Index(std::move(quoted));
    }
    if (const extract::BlockScopes blocks(r.surface()); !blocks.empty()) {
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (extract::free_method(r.surface(), d) &&
                blocks.confines(blocks.at(defs.name_range[d].bytes.begin))) {
                r.of_blocks.edit().push_back(d);
            }
        }
    }
    r.exports = Index(std::move(exports));
    if (r.language == "rust") {
        std::vector<std::pair<Sid, std::uint32_t>> qualified;
        qualified.reserve(defs.size());
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            qualified.emplace_back(r.def_qname[d], d);
            if (defs.kind[d] == extract::DefKind::module && r.rust_exported(d)) {
                r.rust_macro_modules.push_back(d);
            }
            if (defs.parent[d] == kNone && !r.rust_path_of(d).empty()) {
                r.rust_moved.push_back(d);
            }
        }
        r.rust_qualified = Index(std::move(qualified));
        r.macro_blocks = rust_macro_blocks(ws.strings, r.surface());
    }
    const auto& im = r.surface().imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const bool handed = exports_import(r.surface(), i);
        r.reexports = r.reexports || handed;
        if (handed && exports_all(r.surface(), i)) {
            r.star_exports.push_back(i);
        }
    }
    std::vector<std::pair<Sid, std::uint32_t>> bound;
    bound.reserve(im.bound_names.size());
    for (std::uint32_t k = 0; k < im.bound_names.size(); ++k) {
        bound.emplace_back(ws.strings.intern(r.surface().str(im.bound_names[k])), k);
    }
    r.bound = Index(std::move(bound));
    if (r.language == "csharp" || r.language == "php") {
        // Not once it is resolved: a file that comes in the same batch asks for it before.
        r.import_scopes = import_namespaces(r.surface());
    }
    if (r.language == "cpp" || r.language == "c") {
        r.cpp_owners.edit() = cpp_owners(ws.strings, r.surface());
    } else {
        const auto& aliases = *r.surface().namespace_aliases;
        std::vector<std::pair<Sid, std::uint32_t>> given;
        for (std::uint32_t i = 0; i < aliases.size(); ++i) {
            const auto name = r.surface().str(aliases.name[i]);
            const auto sid = ws.strings.intern(name);
            if (r.unseen_names == extract::UnseenNames::package) {
                break; // what the file is called, no definition of it
            }
            if (name != r.surface().str(aliases.target[i]) || r.exports.find(sid).empty()) {
                given.emplace_back(sid, i);
            }
        }
        r.reexports = r.reexports || !given.empty();
        r.exported_as = Index(std::move(given));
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
    std::vector<std::pair<Sid, BaseRow>> bases;
    std::vector<std::pair<Sid, BaseRow>> extends;
    const auto& refs = r.surface().refs;
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.context[i] != extract::RefContext::inherit) {
            continue;
        }
        if (scope_of(r.surface(), i) != kNone) {
            bases.emplace_back(refs.enclosing[i], BaseRow{i});
        } else if (r.surface().quoted_at(refs.range[i].bytes.begin) != kNone) {
            continue; // `include M` that stands alone in a string is of nothing outside it
        } else if (extract::of_singleton_class(refs.mixed(i)) &&
                   refs.receiver_type[i].length == 0) { // else `C.extend(M)`, wherever it stands
            if (const auto around = definition_at(r.surface(), refs.range[i].bytes.begin);
                around != kNone) {
                extends.emplace_back(around, BaseRow{i});
            }
        }
    }
    if (r.language == "swift") {
        // `extension Square: Comparable`, above the class or below it, adds a protocol: the
        // superclass is among those the class itself names, which are asked first.
        const auto& ranges = r.surface().defs.range;
        std::ranges::stable_partition(bases, [&](const auto& base) {
            const auto own = ranges[base.first].bytes;
            const auto at = refs.range[static_cast<std::uint32_t>(base.second)].bytes.begin;
            return own.begin <= at && at < own.end;
        });
    }
    r.bases = RowsOf<BaseRow>(std::move(bases));
    r.extends = RowsOf<BaseRow>(std::move(extends));
    r.speech = speech_of(ws.strings, r);
    r.member_writes = member_writes(ws.strings, r);
    r.class_bases = class_bases(ws.strings, r);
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

std::string_view exported_name(const FileRecord& r, std::uint32_t i, Sid bound) {
    const auto& im = r.surface().imports;
    const auto places = r.bound.find(bound);
    const auto at = std::ranges::lower_bound(places, im.first_bound[i]);
    return at != places.end() && *at < im.first_bound[i] + im.bound_count[i]
               ? r.surface().str(im.exported_names[*at])
               : std::string_view{};
}

std::uint32_t import_of(const extract::Imports& imports, std::uint32_t at) {
    // One that binds nothing starts where the next one does.
    const auto after = std::ranges::upper_bound(imports.first_bound, at);
    return static_cast<std::uint32_t>(after - imports.first_bound.begin()) - 1;
}

bool exports_import(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    if (im.reexport[i] != 0) {
        return true;
    }
    if (facts.language != "python" || im.bound_count[i] == 0) {
        return false;
    }
    const auto k = im.first_bound[i];
    return im.bound_visible[k].empty() &&
           (im.exported_names[k].length != 0 || facts.str(im.bound_names[k]) == "*");
}

bool exports_all(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    return im.bound_count[i] == 0 ||
           (facts.language == "python" && facts.str(im.bound_names[im.first_bound[i]]) == "*");
}

std::string_view ruby_holder(const extract::FileFacts& facts, std::uint32_t row) {
    const auto& refs = facts.refs;
    auto def = refs.enclosing[row];
    if (const auto into = facts.str(refs.receiver_type[row]); def == kNone && !into.empty()) {
        return into.substr(into.rfind(':') + 1); // npos + 1 is 0
    }
    if (def == kNone && extract::of_singleton_class(refs.mixed(row))) {
        def = definition_at(facts, refs.range[row].bytes.begin);
    }
    return def == kNone ? std::string_view{} : facts.str(facts.defs.name[def]);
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
                             facts.str(refs.receiver[r]), positions[owner]++, refs.guarded[r] != 0,
                             refs.mixin[r]);
        } else if (refs.context[r] == extract::RefContext::inherit && ruby) {
            // `extend M` is credited to no class, but its readers are the
            // class's around it (RubyLookup::extended); `other.extend M` no class's.
            // Its qualified name tells `A::C`'s from `B::C`'s.
            const auto made_into = facts.str(refs.receiver_type[r]);
            const auto around = extract::of_singleton_class(refs.mixed(r)) && made_into.empty()
                                    ? definition_at(facts, refs.range[r].bytes.begin)
                                    : kNone;
            const auto name = [&](const auto& names) {
                return around == kNone ? std::string_view{} : facts.str(names[around]);
            };
            // `C.prepend M` is read by whoever asks C.
            const auto into = around == kNone ? made_into : name(facts.defs.qualified_name);
            out.emplace_back(ruby_holder(facts, r), facts.str(refs.name[r]), into,
                             facts.str(refs.receiver[r]), unnamed++, refs.guarded[r] != 0,
                             refs.mixin[r]);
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
            out.emplace_back(b, facts.str(facts.imports.spec[i]),
                             facts.str(facts.imports.exported_names[first + k]),
                             facts.imports.bound_visible[first + k].empty());
        }
    }
    std::ranges::sort(out);
    return out;
}

} // namespace ulsp::analysis::resolve
