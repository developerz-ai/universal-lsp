// Which type a name written in a file is.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "inherited_types.hpp"
#include "lookup.hpp"
#include "package_paths.hpp"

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
    if (InheritedTypes(*this).leaves_doubt(name, o.targets.front(), enclosing)) {
        provenance = Provenance::heuristic;
    }
    return o.targets.front();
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
            std::vector<SymRef> found;
            for (const auto row : self_.by_name.find(consult(last))) {
                if (extract::names_type(facts_.defs.kind[row]) &&
                    facts_.str(facts_.defs.qualified_name[row]) == whole) {
                    found.push_back({file_, row});
                }
            }
            return Outcome::of(std::move(found), Provenance::resolved);
        }
        if (name.starts_with(extract::kTag)) {
            return cpp().c_tag(extract::untagged(name), {.offset = at_, .enclosing = enclosing});
        }
        if (name.starts_with(extract::kModuleType)) { // `new api.Pool()`, api a loaded module
            const auto dot = name.rfind('.');
            const auto module = name.substr(0, dot);
            return loads(facts_, module)
                       ? member_of_type(module, name.substr(dot + 1), RefContext::type, enclosing)
                       : Outcome{};
        }
        if (name.find('.') != std::string_view::npos &&
            (sees_by_import() || self_.unseen_names == extract::UnseenNames::package ||
             self_.language == "csharp")) {
            constexpr int kMaxOwnerDepth = 16;
            const auto root = name.substr(0, name.find('.'));
            const auto sid = consult(root);
            if (sees_by_import() &&
                (parameter_bound(root, RefContext::read, enclosing) ||
                 facts_.binding_at(bindings_around(sid, enclosing), enclosing, at_).visible)) {
                return Outcome::park();
            }
            const auto walk = [&](const auto& next, std::string_view path, int depth) -> Outcome {
                const auto split = path.rfind('.');
                if (split == std::string_view::npos) {
                    auto named = by_name(path, RefContext::type, enclosing);
                    if (!sees_by_import() && named.kind == Outcome::Kind::parked) {
                        // A root not bound as a type may instead start a package path.
                        std::vector<std::uint32_t> rows;
                        if (imports_in_view(sid, enclosing, rows).empty()) {
                            return {};
                        }
                    }
                    return named;
                }
                const auto head = path.substr(0, split);
                const auto leaf = path.substr(split + 1);
                consult(leaf);
                if (depth == kMaxOwnerDepth) {
                    return Outcome::park();
                }
                // An import can bind a module, including a re-export, rather than a class.
                if (sees_by_import()) {
                    if (auto imported = module_member(head, leaf, RefContext::type, enclosing);
                        imported.kind != Outcome::Kind::none) {
                        return imported;
                    }
                }
                auto owner = next(next, head, depth + 1);
                if (const auto at = owner.definition()) {
                    if (owner.provenance != Provenance::resolved) {
                        return Outcome::park();
                    }
                    auto members = find_member(*at, leaf, RefContext::type, 0);
                    return members && !members->empty()
                               ? Outcome::of(std::move(*members), owner.provenance)
                               : Outcome::park();
                }
                if (owner.kind != Outcome::Kind::none) {
                    return Outcome::park();
                }
                return {};
            };
            auto named = walk(walk, name, 0);
            if (named.kind != Outcome::Kind::none || sees_by_import()) {
                return named;
            }
            if (self_.language == "csharp") {
                const auto dot = name.rfind('.');
                return member(name.substr(0, dot), false, name.substr(dot + 1), RefContext::type,
                              enclosing, {});
            }
            return PackagePaths(*this).type(name, enclosing);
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
            return by_name(name, RefContext::type, enclosing);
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
