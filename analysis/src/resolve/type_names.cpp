// Which type a name written in a file is.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "global_types.hpp"
#include "inherited_types.hpp"
#include "lookup.hpp"
#include "package_paths.hpp"
#include "python_uses.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

/// The definition around `at` that is in no other one, or kNone.
std::uint32_t outermost(const extract::FileFacts& facts, std::uint32_t at) {
    auto top = at == extract::kNone ? at : extract::definition_at(facts, at);
    while (top != extract::kNone && facts.defs.parent[top] != extract::kNone) {
        top = facts.defs.parent[top];
    }
    return top;
}

/// The file scope as `at` sees it: where the definition around it starts.
std::uint32_t outside(const extract::FileFacts& facts, std::uint32_t at) {
    const auto top = outermost(facts, at);
    return top == extract::kNone ? at : facts.defs.range[top].bytes.begin;
}

} // namespace

bool is_type_path(std::string_view language, std::string_view name) noexcept {
    return (language == "java" || language == "kotlin" || language == "swift") &&
           name.find('.') != std::string_view::npos && !name.starts_with(extract::kLocalType) &&
           !name.starts_with(extract::kFileType);
}

std::optional<std::size_t> loads(const extract::FileFacts& facts, std::string_view type) {
    if (!type.starts_with(extract::kModuleType)) {
        return std::nullopt;
    }
    const auto& specs = facts.imports.spec;
    const auto row = std::ranges::find(specs, type.substr(extract::kModuleType.size()),
                                       [&](auto spec) { return facts.str(spec); });
    return row == specs.end() ? std::nullopt
                              : std::optional(static_cast<std::size_t>(row - specs.begin()));
}

std::optional<SymRef> Lookup::type_named(std::string_view name, std::uint32_t enclosing,
                                         Provenance& provenance) {
    auto o = types_named(name, enclosing);
    if (self_.language == "c" && o.kind == Outcome::Kind::parked && at_ != extract::kNone) {
        // `node *node`: from there on the variable hides the type it is of, which the
        // file scope around the function still shows.
        o = cpp().c_name(name, RefContext::type, {.offset = outside(facts_, at_)});
    }
    if (!o.certain()) {
        return std::nullopt;
    }
    provenance = o.provenance;
    return o.targets.front();
}

std::optional<SymRef> Lookup::type_in(const TypeIn& in, Provenance& provenance) {
    if (in.type.starts_with(extract::kInPlace) || in.type == GlobalTypes::kOfWindow) {
        return std::nullopt; // no definition: member_of_type() knows its members
    }
    const auto here = std::exchange(at_, in.at);
    std::optional<SymRef> found;
    if (self_.unseen_names == extract::UnseenNames::es_module && !in.itself) {
        const auto o = meant_as(ws_, types_named(in.type, in.enclosing), RefContext::type);
        found = o.certain() ? std::optional(o.targets.front()) : std::nullopt;
        provenance = found ? o.provenance : provenance;
    } else {
        found = type_named(in.type, in.enclosing, provenance);
    }
    if (found && !in.also.empty() && InheritedTypes(*this).differs(in, *found)) {
        provenance = Provenance::heuristic;
    }
    at_ = here;
    return found;
}

Outcome Lookup::types_named(std::string_view name, std::uint32_t enclosing) {
    auto o = [&]() -> Outcome {
        if (name.starts_with(extract::kFileType)) {
            const auto at = std::exchange(at_, outside(facts_, at_));
            auto named = types_named(name.substr(extract::kFileType.size()), extract::kNone);
            at_ = at;
            return named;
        }
        if (name.starts_with(extract::kLocalType)) {
            const auto whole = extract::untagged(name);
            const auto last = whole.substr(whole.find_last_of(".:\\") + 1); // npos + 1 is 0
            for (const auto row : self_.by_name.find(consult(last))) {
                if (extract::names_type(facts_.defs.kind[row]) &&
                    facts_.str(facts_.defs.qualified_name[row]) == whole) {
                    return Outcome::of({{file_, row}}, Provenance::resolved);
                }
            }
            return {};
        }
        if (name.starts_with(extract::kTag)) {
            return cpp().c_tag(extract::untagged(name), {.offset = at_, .enclosing = enclosing});
        }
        if (name.starts_with(extract::kModuleType)) { // `new api.Pool()`, api a loaded module
            const auto dot = name.rfind('.');
            const auto module = name.substr(0, dot);
            return loads(facts_, module)
                       ? member_of_type({.type = module, .file = file_, .enclosing = enclosing},
                                        name.substr(dot + 1), RefContext::type)
                       : Outcome{};
        }
        if (name.find('.') != std::string_view::npos && sees_by_import()) {
            const auto type = type_at(name, enclosing); // `store.Finder`, of a module imported here
            return type ? Outcome::of({*type}, Provenance::resolved) : Outcome{};
        }
        // C#'s `Shop.Order` is what a reference spelled so means: a nested type, one of a
        // namespace, of an alias.
        if (const auto dot = name.rfind('.');
            self_.language == "csharp" && dot != std::string_view::npos) {
            return member(name.substr(0, dot), false, name.substr(dot + 1), RefContext::type,
                          enclosing, {});
        }
        if (is_type_path(self_.language, name)) {
            const auto cut = name.rfind('.');
            const auto type =
                PackagePaths(*this).base(name.substr(0, cut), name.substr(cut + 1), enclosing);
            return type ? Outcome::of({*type}, Provenance::resolved) : Outcome{};
        }
        // From the root, whatever is nearer; in Rust from a crate, which rust_path knows.
        if (self_.language != "cpp" && self_.language != "rust" && name.starts_with("::")) {
            const auto path = name.substr(2);
            consult(cpp_last(path));
            return qualified(cpp_parent(path), cpp_last(path), RefContext::type, extract::kNone);
        }
        // `A::B`, as C++, Ruby and Rust spell it; C++'s `::B` is in the global namespace.
        const bool global =
            self_.language == "cpp" && name.starts_with("::") && name.rfind("::") == 0;
        const auto parent = global ? name.substr(0, 2) : cpp_parent(name);
        if (parent.empty()) {
            return self_.language == "python" ? PythonUses(*this).type_called(name, enclosing)
                                              : by_name(name, RefContext::type, enclosing);
        }
        if (self_.language == "cpp") {
            return cpp().outcome(cpp().qualified(parent, cpp_last(name), RefContext::type,
                                                 {.offset = at_, .enclosing = enclosing}),
                                 RefContext::type);
        }
        if (self_.language == "rust") {
            return rust_path(parent, cpp_last(name), RefContext::type, enclosing);
        }
        consult(cpp_last(name));
        return qualified(parent, cpp_last(name), RefContext::type, enclosing);
    }();
    // `use tokio_stream::{self as stream}`: a file as a module has no row, and is no type.
    // What else the name may be stays in doubt.
    std::erase_if(o.targets, [](SymRef target) { return target.def == extract::kNone; });
    if (o.targets.empty() && o.found()) {
        return {};
    }
    if (o.certain() &&
        rec(o.targets.front().file).surface().defs.kind[o.targets.front().def] == DefKind::macro) {
        return {}; // `#define Id int`: what it stands for is not read
    }
    return o;
}

std::optional<SymRef> Lookup::c_typedef_target(SymRef type, Provenance& provenance) {
    constexpr int kMaxHops = 4; // `typedef A B; typedef B C;`, and cycles in broken source
    for (int hop = 0; hop < kMaxHops; ++hop) {
        const auto& defs = rec(type.file).surface().defs;
        if (defs.kind[type.def] != DefKind::type) {
            return type;
        }
        if (const auto held = c_struct_in(rec(type.file).surface(), type.def)) {
            return SymRef{type.file, *held};
        }
        const auto target = rec(type.file).surface().str(defs.type[type.def]);
        if (target.empty()) {
            return type;
        }
        // By this unit, not the typedef's file: `struct S` may be another header's.
        const auto at = std::exchange(at_, c_place(type));
        const auto next = type_named(target, extract::kNone, provenance);
        at_ = at;
        if (!next) {
            return std::nullopt;
        }
        type = *next;
    }
    return std::nullopt;
}

std::uint32_t Lookup::c_place(SymRef def) const {
    const auto top = outermost(facts_, at_);
    if (def.file == file_ && top != extract::kNone && top != def.def) {
        const auto place = facts_.defs.range[def.def].bytes;
        if (outermost(facts_, place.begin) == top) {
            return place.begin; // of the same function: what is local there is meant
        }
    }
    return outside(facts_, at_); // no struct of the function around `at_`
}

} // namespace ulsp::analysis::resolve
