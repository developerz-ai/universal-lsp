// What a name an import binds to a whole module gives: `store.Finder` after Go's
// `import "shop/store"`, `conf.Color.RED` after Python's `import conf`, `new api.Repo()`
// after `import * as api from "./api"`. One rule in every language where a file sees of
// another only what it imports: the module's own export, then members of what that is.
#include "ambient_modules.hpp"
#include "analysis/types/rules.hpp"
#include "imported_values.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "python_exports.hpp"
#include "python_scopes.hpp"
#include "python_uses.hpp"
#include "records.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <iterator>
#include <span>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

bool Lookup::sees_by_import() const {
    return self_.unseen_names == extract::UnseenNames::module ||
           self_.unseen_names == extract::UnseenNames::es_module;
}

bool Lookup::same_package(SymRef target) const {
    return self_.unseen_names != extract::UnseenNames::package ||
           rec(target.file).package == self_.package;
}

bool Lookup::unimported(SymRef target) const {
    if (target.file == file_ || target.def == extract::kNone) {
        return sees_by_import() && target.file != file_;
    }
    if (self_.language == "go" &&
        paths::dirname(ws_.files.path(target.file)) == paths::dirname(ws_.files.path(file_))) {
        return false; // one package: its files see each other
    }
    if (self_.unseen_names == extract::UnseenNames::package) {
        // `Kit.go()`, `Kit.Part.go()`, and `Kit` is one of a package this file does not name.
        const auto& there = rec(target.file);
        auto top = target.def;
        while (there.surface().defs.parent[top] != extract::kNone) {
            top = there.surface().defs.parent[top];
        }
        const auto brings = [&](std::uint32_t row) {
            const auto& files = self_.imports[row].targets;
            return std::ranges::find(files, target.file) != files.end();
        };
        return there.package != self_.package &&
               std::ranges::none_of(self_.imports_by_name.find(there.def_name[top]), brings) &&
               std::ranges::none_of(self_.wildcard_imports, brings);
    }
    if (self_.language != "lua") {
        // A class in a file of GDScript is that file's; what every file sees is the file itself.
        return sees_by_import() || self_.language == "gdscript";
    }
    // `local M = {}`, `local M = require("m")`: its file's own table, whatever is called `M` here.
    const auto& there = rec(target.file);
    const auto& defs = there.surface().defs;
    const auto whole = there.surface().str(defs.qualified_name[target.def]);
    const auto table = ws_.strings.find(whole.substr(0, whole.find('.')));
    return table && (!there.bound.find(*table).empty() ||
                     std::ranges::any_of(there.by_name.find(*table), [&](std::uint32_t row) {
                         return defs.visibility[row] == extract::Visibility::file;
                     }));
}

/// `class C: from a import f` is seen in the body of C, not in its functions nor in
/// the classes nested in it, nor where the code is `past` its names (python_past_class).
static bool hidden_in_class(const extract::Defs& defs, extract::Span import,
                            std::uint32_t enclosing, bool past) {
    return python_class_skipped(defs, enclosing, past, [&](std::uint32_t p) {
        const auto around = defs.range[p].bytes;
        return around.begin < import.begin && import.end <= around.end;
    });
}

std::span<const std::uint32_t> Lookup::imports_in_view(Sid name, std::uint32_t enclosing,
                                                       std::vector<std::uint32_t>& held) const {
    if (file_ != ws_.asking && self_.language != "python") {
        ws_.names.reads.note(name, "imports_in_view");
    }
    if (self_.scoped_imports.empty()) {
        return self_.imports_by_name.find(name);
    }
    extract::Span innermost;
    const bool python = self_.language == "python";
    const bool past = python && python_past_class(ws_, self_, at_, enclosing);
    self_.scoped_imports.around(name, place(enclosing), [&](const auto& entry) {
        const extract::Span span{entry.begin, entry.end};
        if (!held.empty() && span != innermost) {
            return false;
        }
        if (!python || !hidden_in_class(facts_.defs, span, enclosing, past)) {
            innermost = span;
            held.push_back(entry.row);
        }
        return true;
    });
    std::ranges::reverse(held);
    return held;
}

/// `text` as a name that an import of this file binds; none where none does. Where another file
/// asks, it is noted: that import may come, go or lead elsewhere, which resolves its own file
/// alone. Who asks for one of Python's says of which module (binding_of).
std::optional<Sid> Lookup::bound_here(std::string_view text) const {
    if (file_ == ws_.asking || self_.language == "python") {
        return ws_.strings.find(text);
    }
    const auto sid = ws_.strings.intern(text);
    consulted_.insert(sid);
    return sid;
}

bool Lookup::external_type(std::string_view type, std::uint32_t enclosing) {
    if (type.starts_with(extract::kModuleType)) {
        const auto& specs = facts_.imports.spec;
        for (std::size_t row = 0; row < specs.size(); ++row) {
            if (facts_.str(specs[row]) == type.substr(extract::kModuleType.size())) {
                return self_.imports[row].external;
            }
        }
        return false;
    }
    const auto [outer, held] = extract::wrapped(type);
    if (!held.empty() && self_.type_rules != nullptr) {
        // `Annotated[Repo, Depends()]`: its members are what it holds.
        const auto* rule = self_.type_rules->wrapper(outer);
        if (rule != nullptr && rule->through) {
            return false;
        }
    }
    if (std::ranges::find(self_.globals, outer) != self_.globals.end()) {
        return !by_name(outer, extract::RefContext::read, enclosing).found(); // `declare global`
    }
    if (!sees_by_import()) {
        return false;
    }
    const auto first = bound_here(outer.substr(0, outer.find('.')));
    if (!first || !self_.by_name.find(*first).empty()) {
        return false;
    }
    std::vector<std::uint32_t> seen;
    const auto rows = imports_in_view(*first, enclosing, seen);
    const auto dot = outer.find('.');
    const auto declared_here = [&](std::uint32_t row) {
        AmbientModules modules(*this);
        const auto o =
            dot == std::string_view::npos
                ? modules.named(row, *first, RefContext::type, enclosing)
                : modules.member(row, *first, outer.substr(dot + 1), RefContext::type, enclosing);
        return o.found();
    };
    if (self_.language == "python" && dot == std::string_view::npos &&
        PythonUses(*this).of_library(*first, enclosing)) {
        return true;
    }
    return !rows.empty() && std::ranges::all_of(rows, [&](std::uint32_t row) {
        return self_.imports[row].external && !declared_here(row);
    });
}

Outcome Lookup::same_module(Sid name, RefContext context) {
    // A package is a directory in Go, and in the JVM languages where none is declared:
    // its files share one namespace without importing each other.
    if (!self_.directory_package) {
        return {};
    }
    if (!self_.surface().package.empty() && self_.unseen_names == extract::UnseenNames::package) {
        return jvm_package(name, context, std::span(&self_.package, 1), false);
    }
    const bool jvm = self_.unseen_names == extract::UnseenNames::package;
    std::vector<SymRef> found;
    for (const auto f : ws_.files.in_dir(paths::dirname(ws_.files.path(file_)))) {
        const auto& r = rec(f);
        if (f == file_ || !r.live || r.family != self_.family ||
            (jvm && r.package != self_.package)) {
            continue;
        }
        if (const auto rows = r.exports.find(name); !rows.empty()) {
            for (const auto d : rows) {
                ++ws_.candidates_examined;
                const auto& defs = r.surface().defs;
                if (accepts(r.language, context, defs.kind[d]) && !is_member(r.surface(), d) &&
                    seen_bare(self_, r, d) &&
                    !(jvm && defs.visibility[d] == extract::Visibility::private_)) {
                    found.push_back({f, d});
                }
            }
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

Tri Lookup::behind_import(std::string_view path, std::uint32_t enclosing) const {
    if (!sees_by_import()) {
        return Tri::no;
    }
    // `import a.b` binds the whole of `a.b`.
    const auto dot = path.find('.');
    for (auto end = dot; end != std::string_view::npos; end = path.find('.', end + 1)) {
        const auto bound = path.substr(0, end);
        const auto name = end == dot ? bound_here(bound) : ws_.strings.find(bound);
        std::vector<std::uint32_t> seen;
        const auto rows =
            name ? imports_in_view(*name, enclosing, seen) : std::span<const std::uint32_t>{};
        if (!rows.empty()) {
            const auto external = [&](std::uint32_t row) { return self_.imports[row].external; };
            return std::ranges::all_of(rows, external) ? Tri::yes : Tri::maybe;
        }
    }
    return Tri::no;
}

bool Lookup::binds_module(std::uint32_t row, std::string_view bound) const {
    // An ECMAScript `import d from` says no name either, and binds a value.
    const auto name = ws_.strings.find(bound);
    return self_.unseen_names == extract::UnseenNames::module &&
           (self_.language == "go" || self_.language == "python") && bound != "*" &&
           (!name || exported_name(self_, row, *name).empty());
}

std::vector<FileId> Lookup::exporters(std::uint32_t row) const {
    const auto& targets = self_.imports[row].targets;
    if (self_.language != "python" || targets.empty()) {
        return targets;
    }
    // `from pkg import run, till`: pkg/run.py is what `run` may be, and says nothing of `till`.
    return python_named(ws_, file_, row);
}

std::optional<SymRef> Lookup::type_at(std::string_view path, std::uint32_t enclosing, int depth) {
    constexpr int max_depth = 16; // a class in a class in a package
    const auto dot = path.rfind('.');
    if (dot == std::string_view::npos) {
        // A variable of the name is an object, not the class called that.
        const auto name = consult(path);
        if (facts_.binding_at(bindings_around(name, enclosing), enclosing, at_).visible) {
            return std::nullopt;
        }
        const auto o = by_name(path, RefContext::type, enclosing);
        return o.provenance == Provenance::resolved ? o.definition() : std::nullopt;
    }
    const auto last = path.substr(dot + 1);
    const auto head = path.substr(0, dot);
    if (const auto o = module_member(head, last, RefContext::type, enclosing);
        o.kind != Outcome::Kind::none) {
        return o.definition();
    }
    const auto owner =
        depth == max_depth ? std::optional<SymRef>{} : type_at(head, enclosing, depth + 1);
    if (!owner) {
        return std::nullopt;
    }
    consult(last);
    const auto found = member_of(*owner, last, RefContext::type, 0);
    return found.size() == 1 ? std::optional(found.front()) : std::nullopt;
}

Outcome Lookup::module_member(std::string_view module, std::string_view name, RefContext context,
                              std::uint32_t enclosing) {
    const auto bound = bound_here(module);
    auto o = bound ? imported_member(*bound, name, context, enclosing) : Outcome{};
    if (self_.language == "python") {
        o = PythonUses(*this).member(std::move(o), module, name, context, enclosing);
    }
    if (o.kind != Outcome::Kind::none || module.find('.') == std::string_view::npos) {
        return o;
    }
    const auto files = modules_at(module, enclosing);
    if (files.empty()) {
        return o;
    }
    o = in_exports(files, name, context);
    return o.kind == Outcome::Kind::none && context == RefContext::call
               ? in_exports(files, name, RefContext::read) // `date = wrap(..)`
               : o;
}

/// The files of the module that `path` leads to, each step proven: an import binds the first name
/// to a module, which hands on another as the next (`export * as iso from './iso'`). None: it is
/// no such path.
std::vector<FileId> Lookup::modules_at(std::string_view path, std::uint32_t enclosing) {
    constexpr auto max_names = 16; // a module may hand on itself
    const auto dot = path.find('.');
    if (std::ranges::count(path, '.') > max_names ||
        self_.unseen_names != extract::UnseenNames::es_module) {
        return {};
    }
    const auto first = bound_here(path.substr(0, dot));
    if (!first) {
        return {};
    }
    std::vector<std::uint32_t> held;
    const auto rows = imports_in_view(*first, enclosing, held);
    if (rows.size() != 1 || self_.imports[rows.front()].external) {
        return {};
    }
    auto files = self_.imports[rows.front()].targets;
    const auto into = [&](std::string_view name) {
        in_exports(files, name, RefContext::type); // walks there, where another module may have it
        const auto walk = ws_.export_walks.find(
            WalkAsked{.files = files, .name = consult(name), .at = extract::kNone});
        files.clear();
        if (walk != ws_.export_walks.end() && walk->second.one_module()) {
            // Not by `=`, in which GCC 13 sees a null pointer that is not there.
            std::ranges::copy(walk->second.modules, std::back_inserter(files));
        }
    };
    if (const auto item = exported_name(self_, rows.front(), *first);
        takes_default(self_.surface(), rows.front(), item)) {
        if (!says_default(files)) {
            return {};
        }
        into(kDefaultExport);
    } else if (!item.empty() && item != extract::kWholeModule) {
        into(item);
    }
    for (auto at = dot; at != std::string_view::npos && !files.empty();) {
        const auto next = path.find('.', at + 1);
        into(path.substr(at + 1, next == std::string_view::npos ? next : next - at - 1));
        at = next;
    }
    return files;
}

Outcome Lookup::through_path(std::string_view path, std::string_view name, RefContext context,
                             std::uint32_t enclosing) {
    if (!sees_by_import()) {
        return {};
    }
    // Go's `m.FS.Open()`: the type embedded in m's under that name.
    const auto dot = path.rfind('.');
    if (const auto value = path.substr(0, dot);
        self_.language == "go" && value.find('.') == std::string_view::npos) {
        const auto row =
            facts_.binding_at(bindings_around(consult(value), enclosing), enclosing, at_).row;
        auto p = Provenance::resolved;
        if (const auto cls = row ? type_named(facts_.str(facts_.bindings.type[*row]), enclosing, p)
                                 : std::nullopt) {
            const auto& there = rec(cls->file);
            for (const auto each : there.bases.find(cls->def)) {
                if (there.base(each).name != path.substr(dot + 1)) {
                    continue;
                }
                Lookup of(ws_, cls->file, there.surface(), consulted_, stems_);
                if (const auto base = of.proven_base(each)) {
                    return Outcome::of(member_of(*base, name, context, 0), p);
                }
            }
        }
    }
    // Python's `import a.b` binds the whole of `a.b`.
    if (auto o = module_member(path, name, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    // Nothing here is called what the path starts with: most are a variable's (`self.repo`).
    const auto first = ws_.strings.find(path.substr(0, path.find('.')));
    if (!first || (self_.imports_by_name.find(*first).empty() &&
                   self_.by_name.find(*first).empty() && self_.wildcard_imports.empty())) {
        return {};
    }
    if (const auto owner = type_at(path, enclosing)) {
        return Outcome::of(self_.unseen_names == extract::UnseenNames::es_module
                               ? called_on(*owner, name, context)
                               : member_of(*owner, name, context, 0),
                           Provenance::resolved);
    }
    // `api.shared.get()`: a variable of the module.
    return held_member(
        module_member(path.substr(0, dot), path.substr(dot + 1), RefContext::read, enclosing), name,
        context);
}

std::vector<SymRef> Lookup::called_on(SymRef owner, std::string_view name, RefContext context) {
    // Of what is named, `Door.open()`, where it is not asked for `this`.
    const OfSide of(side_, side_ == MemberSide::either ? MemberSide::statics : side_);
    if (const auto row = constant_beside(rec(owner.file), owner.def); row && of_value(context)) {
        const SymRef constant{owner.file, *row};
        if (auto held = held_member(Outcome::of({constant}, Provenance::resolved), name, context);
            held.found()) {
            return std::move(held.targets); // `const Kit: Shelf = make({ .. })`: what a Shelf has
        }
        owner = constant;
    }
    auto found = member_of(owner, name, context, 0);
    if (found.empty() && context == RefContext::call && self_.callable_fields) {
        // `Api.load()` of `class Api { static load = () => 1; }`
        found = member_of(owner, name, RefContext::read, 0);
        std::erase_if(found, [&](SymRef t) {
            return t.def == extract::kNone ||
                   !may_hold_function(rec(t.file).surface().defs.kind[t.def]);
        });
    }
    return found;
}

Outcome Lookup::held_member(const Outcome& value, std::string_view name, RefContext context) {
    if (!sees_by_import() || !value.certain() || value.provenance != Provenance::resolved ||
        !(context == RefContext::call || context == RefContext::read ||
          context == RefContext::write) ||
        walks_ >= kMaxWalks) {
        return {};
    }
    const auto target = value.targets.front();
    if (target.def == extract::kNone) {
        return {};
    }
    const auto told = [](const Outcome& o) {
        return o.certain() && o.provenance == Provenance::resolved;
    };
    ImportedValues values(*this);
    if (const auto held = values.held(target)) {
        Lookup in(ws_, held->file, rec(held->file).surface(), consulted_, stems_);
        in.at_ = held->at;
        in.walks_ = static_cast<std::uint8_t>(walks_ + 1);
        if (auto o = in.member_of_type(*held, name, context); told(o)) {
            return o;
        }
    }
    auto own = values.written_in(target, name, context);
    return told(own) ? own : Outcome{};
}

} // namespace ulsp::analysis::resolve
