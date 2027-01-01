// What the other files of the workspace can ask of a file's definitions (Entry): a change of it
// has them resolved again.
#include "records.hpp"
#include "rust_shown.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace ulsp::analysis::resolve {

using extract::kNone;

/// What another file's lookup reads of `def` beside its name, kind and type: modifiers, whether
/// it stands in a block, and whether a Rust module is a file. All the modifiers but those listed
/// here: one that is new is told of until somebody says that no other file reads it.
static std::uint32_t read_elsewhere(const FileRecord& r, std::uint32_t def) {
    namespace m = extract::modifier;
    // The first four no rule reads of another file. The rest is told elsewhere: what a module
    // exports (FileRecord::kept), a `typedef` (c_names), on what an extension is called (Entry),
    // the file that a `#[path]` names (rust_shown). `conditional` is Rust's alone.
    constexpr std::uint32_t untold = m::async_ | m::const_ | m::implicit | m::mixin | m::exported |
                                     m::conditional | m::typedef_ | m::receiver | m::relocated;
    constexpr std::uint32_t untold_of_rust = untold & ~(m::conditional | m::exported);
    // Past every modifier, and in the 32 bits returned.
    static_assert(m::last + 1U < 32U);
    constexpr std::uint32_t out_of_line = 1U << (m::last + 1U);
    constexpr std::uint32_t in_a_block = out_of_line; // of any other language
    const std::uint32_t modifiers = r.surface().defs.modifiers[def];
    if (r.language != "rust") {
        return (modifiers & ~untold) | (r.surface().block_of(def).empty() ? 0U : in_a_block);
    }
    return (modifiers & ~untold_of_rust) | (rust_out_of_line(r, def) ? out_of_line : 0U);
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

namespace {

/// What a Kotlin file says of where a type is from: the import that binds its first name, or
/// every package the file opens.
class KotlinTypeSources {
public:
    explicit KotlinTypeSources(const extract::FileFacts& facts) {
        const auto& imports = facts.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto spec = std::hash<std::string_view>{}(facts.str(imports.spec[i]));
            if (imports.bound_count[i] == 0) {
                opened_ += spec; // in whatever order
            } else {
                named_.try_emplace(facts.str(imports.bound_names[imports.first_bound[i]]), spec);
            }
        }
    }

    std::uint64_t of(std::string_view type) const {
        const auto named = named_.find(type.substr(0, type.find('.')));
        return named == named_.end() ? opened_ : named->second;
    }

private:
    std::unordered_map<std::string_view, std::uint64_t> named_;
    std::uint64_t opened_ = 0;
};

} // namespace

std::vector<PlacedEntry> entries(const FileRecord& r) {
    std::vector<PlacedEntry> out;
    out.reserve(r.def_name.size());
    const auto& defs = r.surface().defs;
    const auto& arity = *r.surface().arity;
    std::vector<std::uint64_t> takes(r.def_name.size());
    for (std::size_t f = 0; f < arity.function.size(); ++f) {
        // A default is also read from a scope a syntax error put it in.
        const bool errors = arity.least[f] != arity.most[f] && r.surface().syntax_errors;
        // Whether what it overrides may say more of its defaults (Overloads::takes).
        const auto more = defs.modifiers[arity.function[f]] &
                          (extract::modifier::override_ | extract::modifier::partial);
        const auto shape = arity.shape.empty() ? std::uint8_t{0} : arity.shape[f];
        // types() is 0 but in C and C++ (Arity::parameters): a shape has its bits elsewhere.
        const auto rest = c_family(r.language)
                              ? std::uint64_t{shape}
                              : std::uint64_t{shape} << 15U | std::uint64_t{more}; // C# and Kotlin
        takes[arity.function[f]] = arity.types(f) << 32U | rest << 17U | (errors ? 1U << 16U : 0U) |
                                   (arity.least[f] + 1U) << 8U | arity.most[f];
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
    if (r.surface().given->size() != 0) {
        // Which macros say whether it is there.
        const RustGivenTo given(r.surface(), RustMacrosAbove(r.surface()));
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (const auto to = given.at(defs.name_range[d].bytes.begin); to != 0) {
                takes[d] = takes[d] * 31U + to;
            }
        }
    }
    std::optional<KotlinTypeSources> sources;
    for (std::uint32_t d = 0; d < defs.csharp_identity.size(); ++d) {
        takes[d] = takes[d] * 31U +
                   std::hash<std::string_view>{}(r.surface().str(defs.csharp_identity[d]));
    }
    for (std::uint32_t d = 0; r.language == "kotlin" && d < defs.size(); ++d) {
        if (const auto type = r.surface().receiver_of(d); !type.empty()) {
            if (!sources) {
                sources.emplace(r.surface());
            }
            // Which class that is, where none here is called so (KotlinLookup::may_be_one).
            takes[d] = takes[d] * 31U + sources->of(type);
        }
    }
    std::vector<std::uint32_t> methods(r.language == "python" ? defs.size() : 0, kNone);
    for (std::uint32_t d = 0; d < methods.size(); ++d) { // of each class the last so far
        const auto cls = defs.parent[d];
        if (cls != kNone && extract::callable(defs.kind[d])) {
            methods[cls] = d;
        } else if (cls != kNone && assigned_in(defs, methods[cls], d)) {
            takes[d] = 1; // else the body declares it (PythonUses::declared)
        }
    }
    const auto& tests = r.surface().tests;
    // Beside tests it is handed to nobody elsewhere (Providers::handed).
    const std::uint64_t beside = std::ranges::any_of(tests.kind, extract::runs) ? 2U : 0U;
    for (std::uint32_t t = 0; t < tests.size(); ++t) {
        if (extract::provides(tests.kind[t]) && tests.def[t] != kNone) {
            // Whether a framework hands it to anybody, and by which name.
            const auto name = std::hash<std::string_view>{}(r.surface().str(tests.name[t]));
            takes[tests.def[t]] = std::uint64_t{name} << 2U | beside | 1U;
        }
    }
    const bool cpp = r.language == "cpp";
    const auto entry = [&](std::uint32_t d, Sid name, Sid qname) {
        // Which block of a C++ namespace is which, nobody asks (entries_seen).
        const bool block = cpp && defs.kind[d] == extract::DefKind::module;
        out.push_back(
            {Entry(name, qname, defs.kind[d], r.def_type[d], read_elsewhere(r, d),
                   defs.visibility[d] == extract::Visibility::file, r.surface().called_with(d),
                   defs.visibility[d], r.script, takes[d],
                   (defs.modifiers[d] & extract::modifier::receiver) != 0,
                   r.surface().receiver_of(d), block ? 0U : defs.ordinal[d], around(defs, d)),
             d});
    };
    for (std::uint32_t d = 0; d < r.def_name.size(); ++d) {
        if (!r.is_confined(d)) { // else no other file asks for it
            entry(d, r.def_name[d], r.def_qname[d]);
        }
    }
    for (const auto& f : r.folded) { // who asked for it in another case
        entry(f.def, f.name, f.qname);
    }
    for (const auto& [def, name] : r.provided_as) {
        entry(def, name, name);
    }
    std::ranges::sort(out, {}, &PlacedEntry::entry);
    return out;
}

} // namespace ulsp::analysis::resolve
