// What an import binds in the file that writes it: the definition behind an
// imported name, and behind a member of an imported module. Which files a
// spec means is imports.cpp's.
#include "ambient_modules.hpp"
#include "closed_sets.hpp"
#include "imported_values.hpp"
#include "imports.hpp"
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "python_scopes.hpp"
#include "records.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

Outcome static_import_outcome(std::vector<SymRef> members, bool external, Outcome::Kind missing) {
    auto result = Outcome::of(std::move(members), graph::Provenance::resolved);
    if (result.kind == Outcome::Kind::none) {
        result.kind = external ? Outcome::Kind::external : missing;
    } else if (external && result.certain()) {
        result.demote();
    }
    return result;
}

/// One name, one binding: of two imports of it in one place (Python's `try` and
/// `except ImportError`) the file does not say which one runs.
bool binds_once(const FileRecord& record) {
    const std::string_view language = record.language;
    return record.unseen_names == extract::UnseenNames::es_module || language == "python" ||
           language == "lua" || language == "luau" || language == "zig" || language == "gdscript";
}

/// What several imports of one name give together.
class OneOf {
public:
    /// Of an import that names no file here.
    void add_from_outside(const Outcome& found) {
        add(found);
        external_ = external_ || !found.found();
    }

    void add(const Outcome& found) {
        missed_ = missed_ || !found.certain();
        refs_.insert(refs_.end(), found.targets.begin(), found.targets.end());
    }

    Outcome outcome() {
        auto o = Outcome::of(std::move(refs_), graph::Provenance::resolved);
        if (missed_) {
            o.demote();
        }
        if (o.kind == Outcome::Kind::none && external_) {
            o.kind = Outcome::Kind::external;
        }
        return o;
    }

private:
    std::vector<SymRef> refs_;
    bool external_ = false;
    bool missed_ = false;
};

} // namespace

void index_imports(Workspace& ws, FileRecord& rec) {
    const auto& facts = rec.surface();
    rec.wildcard_imports.clear();
    rec.star_packages.clear();
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    const auto& visible = facts.imports.bound_visible;
    const bool scoped =
        std::ranges::any_of(visible, [](extract::Span span) { return !span.empty(); });
    rec.scoped_imports = {};
    for (std::uint32_t i = 0; i < rec.imports.size(); ++i) {
        const auto bound = bound_names(facts, i);
        // PHP calls a function in any case: what `use function` binds is its folded name.
        const bool any_case = rec.language == "php" &&
                              facts.str(facts.imports.spec[i]).starts_with(detail::kPhpFunction);
        for (std::uint32_t k = 0; k < bound.size(); ++k) {
            const auto b = bound[k];
            by_name.emplace_back(ws.strings.intern(any_case ? php_folded(b) : std::string(b)), i);
            if (const auto seen = visible[facts.imports.first_bound[i] + k]; scoped) {
                rec.scoped_imports.add(by_name.back().first, seen.begin,
                                       seen.empty() ? extract::kNone : seen.end, i);
            }
        }
        const auto& res = rec.imports[i];
        if (bound.empty() && !res.implicit_binding.empty()) {
            by_name.emplace_back(ws.strings.intern(res.implicit_binding), i);
        }
        if (res.wildcard) {
            rec.wildcard_imports.push_back(i);
            if (const auto spec = facts.str(facts.imports.spec[i]);
                rec.language == "kotlin" && spec.ends_with(".*")) {
                rec.star_packages.push_back(ws.strings.intern(spec.substr(0, spec.size() - 2)));
            }
        }
    }
    std::ranges::sort(rec.star_packages);
    rec.imports_by_name = Index(std::move(by_name));
    rec.scoped_imports.index();
}

std::uint32_t Lookup::place(std::uint32_t enclosing) const {
    if (enclosing == extract::kNone) {
        return at_;
    }
    const auto around = facts_.defs.range[enclosing].bytes;
    return at_ >= around.begin && at_ < around.end ? at_ : around.begin;
}

/// `class C: from a import f` is seen in the body of C, not in its functions nor in
/// the classes nested in it.
static bool hidden_in_class(const extract::Defs& defs, extract::Span import,
                            std::uint32_t enclosing) {
    return python_class_skipped(defs, enclosing, [&](std::uint32_t p) {
        const auto around = defs.range[p].bytes;
        return around.begin < import.begin && import.end <= around.end;
    });
}

std::span<const std::uint32_t> Lookup::imports_in_view(Sid name, std::uint32_t enclosing,
                                                       std::vector<std::uint32_t>& held) const {
    if (self_.scoped_imports.empty()) {
        return self_.imports_by_name.find(name);
    }
    extract::Span innermost;
    self_.scoped_imports.around(name, place(enclosing), [&](const auto& entry) {
        const extract::Span span{entry.begin, entry.end};
        if (!held.empty() && span != innermost) {
            return false;
        }
        if (self_.language != "python" || !hidden_in_class(facts_.defs, span, enclosing)) {
            innermost = span;
            held.push_back(entry.row);
        }
        return true;
    });
    std::ranges::reverse(held);
    return held;
}

Outcome Lookup::imported(Sid name, std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    const bool any_case = self_.language == "php" && context == extract::RefContext::call;
    const auto rows = imports_in_view(any_case ? consult(php_folded(text)) : name, enclosing, held);
    OneOf one_of;
    const bool exclusive = rows.size() > 1 && binds_once(self_);
    auto scope = extract::kNone;
    const bool scoped = !self_.import_scopes.empty();
    const auto in_scope = [&](std::uint32_t row) {
        if (self_.language == "php") { // a function and a class can both be called `f`
            const auto& facts = self_.surface();
            if (detail::php_use_kind(facts.str(facts.imports.spec[row])) !=
                detail::php_use_kind(context)) {
                return false;
            }
        }
        return !scoped || self_.import_scopes[row] == scope;
    };
    if (!rows.empty() && scoped) {
        const auto& defs = self_.surface().defs;
        for (auto row = enclosing; row != extract::kNone; row = defs.parent[row]) {
            if (defs.kind[row] == extract::DefKind::module) {
                scope = row;
                if (self_.language == "php" || std::ranges::any_of(rows, in_scope)) {
                    break;
                }
                scope = extract::kNone;
            }
        }
    }
    std::vector<SymRef> members;
    bool external_static = false;
    bool named_static = false;
    const bool java_call = self_.language == "java" && context == extract::RefContext::call;
    if (std::ranges::any_of(rows, in_scope)) {
        if (self_.language == "csharp") { // a type of a namespace inside the alias's is nearer
            const auto& facts = self_.surface();
            const auto space = scope == extract::kNone
                                   ? std::string_view{}
                                   : facts.str(facts.defs.qualified_name[scope]);
            auto o = detail::csharp_visible_type(ws_, file_, text, context, enclosing, space);
            if (o.found()) {
                ClosedSets(*this).of_places(o);
                return o;
            }
        }
        for (const auto i : rows) {
            if (!in_scope(i)) {
                continue;
            }
            const auto& imp = self_.imports[i];
            if (!imp.external && imp.targets.empty() && !exclusive) {
                if (auto here = AmbientModules(*this).named(i, name, context, enclosing);
                    here.found()) {
                    return here; // `./store` is not indexed, and this file adds to it
                }
            }
            const auto spec = self_.surface().str(self_.surface().imports.spec[i]);
            if (self_.language == "java" && spec.starts_with("static ")) {
                named_static = true;
                if (imp.external) {
                    external_static = true;
                } else {
                    const auto type = spec.substr(7, spec.rfind('.') - 7);
                    const auto matching = java_static_members(imp.targets, type, text, context);
                    members.insert(members.end(), matching.begin(), matching.end());
                }
                continue;
            }
            if (imp.external) {
                auto elsewhere = AmbientModules(*this).named(i, name, context, enclosing);
                if (exclusive) {
                    one_of.add_from_outside(elsewhere);
                    continue;
                }
                if (elsewhere.found()) {
                    return elsewhere;
                }
                Outcome o;
                o.kind = Outcome::Kind::external;
                return o;
            }
            if (imp.declaring_only && self_.language == "csharp") {
                auto matches =
                    detail::csharp_alias_declarations(ws_, self_, i, consult(imp.original));
                std::erase_if(matches, [&](SymRef ref) {
                    return !accepts(context, rec(ref.file).surface().defs.kind[ref.def]);
                });
                if (!matches.empty()) {
                    return Outcome::of(std::move(matches), graph::Provenance::resolved);
                }
                continue;
            }
            if (imp.declaring_only) {
                const auto declared = consult(imp.original);
                std::vector<SymRef> found;
                for (const auto file : imp.targets) {
                    const auto& target = rec(file);
                    for (const auto row : target.by_name.find(declared)) {
                        ++ws_.candidates_examined;
                        if (accepts(context, target.surface().defs.kind[row]) &&
                            (!spec.starts_with("static ") || target.is_static(row)) &&
                            target.declares_import(spec, row)) {
                            found.push_back({file, row});
                        }
                    }
                }
                if (!found.empty()) {
                    return Outcome::of(std::move(found), graph::Provenance::resolved);
                }
                continue;
            }
            // A Swift import binds its module, whichever declaration it shows.
            const bool renamed = !imp.original.empty() && self_.language != "swift";
            if (binds_module(i, text)) {
                continue;
            }
            const auto exported = exported_name(self_, i, name);
            if (exported == extract::kWholeModule) { // no export of it, whatever one is called
                return Outcome::park();
            }
            const auto from = exporters(i);
            const bool said = takes_default(self_.surface(), i, exported) && says_default(from);
            const bool by_default = exported == kDefaultExport && !said;
            auto o = in_exports(from,
                                said                             ? kDefaultExport
                                : renamed                        ? imp.original
                                : exported.empty() || by_default ? text
                                                                 : exported,
                                context);
            if (by_default) {
                o.demote(); // the module's default is called that, most likely
            }
            if (exclusive && o.kind != Outcome::Kind::over_cap) {
                one_of.add(o);
            } else if (o.kind != Outcome::Kind::none) {
                return o;
            }
        }
        if (auto o = one_of.outcome(); o.kind != Outcome::Kind::none) {
            return o;
        }
        // Calls can pass to on-demand imports when named imports are inapplicable.
        // The extracted call facts do not prove applicability.
        if (!java_call || !named_static) {
            return static_import_outcome(std::move(members), external_static,
                                         Outcome::Kind::parked);
        }
    }
    if (self_.language == "csharp") {
        auto o = detail::csharp_visible_type(ws_, file_, text, context, enclosing);
        ClosedSets(*this).of_places(o);
        return o;
    }
    const auto named_members = members.size();
    // What the package itself declares, no import on demand hides (JLS 6.4.1). In Kotlin one may
    // still have the function that takes a call the package's cannot.
    const bool jvm = self_.unseen_names == extract::UnseenNames::package;
    const auto own =
        jvm && !self_.wildcard_imports.empty() ? same_module(name, context) : Outcome{};
    const bool overloads =
        self_.language == "kotlin" && own.found() &&
        !extract::names_type(
            rec(own.targets.front().file).surface().defs.kind[own.targets.front().def]);
    std::vector<FileId> wild;
    std::vector<Sid> packages; // one spans the modules of a build
    for (const auto i : self_.wildcard_imports) {
        const auto& imp = self_.imports[i];
        if (const auto seen = self_.surface().imports.visible[i];
            !seen.empty() && (place(enclosing) < seen.begin || place(enclosing) >= seen.end)) {
            continue;
        }
        const auto spec = self_.surface().str(self_.surface().imports.spec[i]);
        if (own.found() && !overloads && !spec.starts_with("static ")) {
            continue;
        }
        if (jvm && !imp.original.empty()) {
            if (self_.language == "java" && spec.starts_with("static ")) {
                external_static = external_static || (java_call && imp.external);
                auto on_demand = java_static_members(imp.targets, imp.original, text, context);
                // JLS 6.4.1: a single static import shadows on-demand methods of its signature.
                std::erase_if(on_demand, [&](SymRef candidate) {
                    return std::ranges::any_of(
                        std::span(members).first(named_members), [&](SymRef by_name) {
                            return candidate == by_name ||
                                   same_java_parameters(by_name, candidate) == Tri::yes;
                        });
                });
                members.insert(members.end(), on_demand.begin(), on_demand.end());
                continue;
            }
            if (named_static) {
                continue;
            }
            const auto request = imp.original + "." + std::string(text);
            for (const auto file : imp.targets) {
                const auto& target = rec(file);
                for (const auto row : target.by_name.find(name)) {
                    ++ws_.candidates_examined;
                    const auto kind = target.surface().defs.kind[row];
                    // Java's import is of types alone. Kotlin's of what a class of Java has is
                    // of what needs no object.
                    const bool imported =
                        self_.language != "java" && !shares_packages(self_, target)
                            ? true
                            : accepts(extract::RefContext::type, kind) ||
                                  (self_.language != "java" &&
                                   (target.is_static(row) || kind == extract::DefKind::constant ||
                                    kind == extract::DefKind::enum_member));
                    if (imported && accepts(context, kind) &&
                        target.declares_import(request, row)) {
                        members.push_back({file, row});
                    }
                }
            }
        } else if (!named_static) {
            wild.insert(wild.end(), imp.targets.begin(), imp.targets.end());
            if (const auto package = ws_.strings.find(spec.substr(0, spec.rfind('.')));
                package && jvm) {
                packages.push_back(*package);
            }
        }
    }
    if (named_static || external_static) {
        const auto missing = named_static ? Outcome::Kind::parked : Outcome::Kind::none;
        return static_import_outcome(std::move(members), external_static, missing);
    }
    auto exported = in_exports(wild, text, context);
    // Asked again below, of what the other modules have of it.
    if (self_.language == "kotlin" && std::ranges::any_of(exported.targets, [&](SymRef t) {
            return kept_in_module(ws_, file_, t);
        })) {
        exported = {};
    }
    if (exported.kind == Outcome::Kind::none && !packages.empty()) {
        // `wild` has the files of the nearest module alone, which may lack what another's have.
        exported = jvm_package(name, context, packages, true);
    }
    if ((members.empty() && !(overloads && exported.found())) ||
        exported.kind == Outcome::Kind::over_cap) {
        return exported;
    }
    members.insert(members.end(), exported.targets.begin(), exported.targets.end());
    if (overloads) {
        members.insert(members.end(), own.targets.begin(), own.targets.end());
    }
    return Outcome::of(std::move(members), graph::Provenance::resolved);
}

Outcome Lookup::imported_member(Sid receiver, std::string_view name, extract::RefContext context,
                                std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    const auto rows = imports_in_view(receiver, enclosing, held);
    const bool exclusive = rows.size() > 1 && binds_once(self_);
    OneOf one_of;
    for (const auto row : rows) {
        const auto& imp = self_.imports[row];
        if (imp.external) {
            auto elsewhere = AmbientModules(*this).member(row, receiver, name, context, enclosing);
            if (exclusive) {
                one_of.add_from_outside(elsewhere);
                continue;
            }
            if (elsewhere.found()) {
                return elsewhere;
            }
            Outcome out;
            out.kind = Outcome::Kind::external;
            return out;
        }
        if (imp.declaring_only && self_.unseen_names == extract::UnseenNames::package) {
            continue; // a type or an object: what else its file has at the top is none of it
        }
        if (self_.language == "swift" && !imp.original.empty() && imp.original != name) {
            continue; // `import struct Geometry.Circle` shows no `Geometry.Square`
        }
        auto item = exported_name(self_, row, receiver);
        const bool takes = takes_default(self_.surface(), row, item);
        const bool said = takes && says_default(imp.targets);
        if (self_.unseen_names == extract::UnseenNames::es_module && !said &&
            (takes || item.empty())) {
            // `export default new Till()`: a Till, whatever is called as the import is. `require`
            // gives what CommonJS adds to it as well, `module.exports.open = ..`.
            if (auto made = ImportedValues(*this).of_made(imp.targets, takes, name, context);
                made.kind != Outcome::Kind::none) {
                if (!made.found()) { // and never what the class of the name has for certain
                    auto other = in_exports(imp.targets, name, context);
                    other.demote_if([&](SymRef) { return takes; });
                    other = other.found() ? other
                                          : global(consult(name), context, true, false, enclosing);
                    made = other.kind == Outcome::Kind::none ? made : other;
                }
                if (!exclusive) {
                    return made;
                }
                one_of.add(made);
                continue;
            }
        }
        const bool by_default = item == kDefaultExport && !said;
        item = said                            ? kDefaultExport
               : by_default                    ? ws_.strings.str(receiver)
               : item == extract::kWholeModule ? std::string_view{}
                                               : item;
        auto out = item.empty() ? in_exports(imp.targets, name, context)
                                : item_member(row, item, name, context);
        if (item.empty() && context == extract::RefContext::call &&
            out.kind == Outcome::Kind::none && holds_functions(self_.language)) {
            // Go's `var New = errors.New`: the module's variable is what is called.
            if (auto value =
                    values_of(ws_, in_exports(imp.targets, name, extract::RefContext::read));
                value.certain() && value.targets.front().def != extract::kNone &&
                may_hold_function(rec(value.targets.front().file)
                                      .surface()
                                      .defs.kind[value.targets.front().def])) {
                out = std::move(value);
            } else if (self_.language == "go") {
                out.kind = Outcome::Kind::parked; // the package has it, or nothing does
            }
        }
        if (by_default) {
            out.demote();
        }
        if (self_.language == "lua" || self_.language == "luau") {
            // `local utils = require "utils"; utils.load()`: of a module's functions called
            // `load`, the one of its table `utils`.
            const auto whole = std::string(ws_.strings.str(receiver)) + "." + std::string(name);
            std::vector<SymRef> own;
            std::ranges::copy_if(out.targets, std::back_inserter(own), [&](SymRef t) {
                const auto& there = rec(t.file).surface();
                return t.def != extract::kNone &&
                       there.str(there.defs.qualified_name[t.def]) == whole;
            });
            if (!own.empty()) {
                out = Outcome::of(std::move(own), graph::Provenance::resolved);
            }
        }
        if (exclusive) {
            one_of.add(out);
        } else if (out.kind != Outcome::Kind::none) {
            return out;
        }
    }
    return one_of.outcome();
}

} // namespace ulsp::analysis::resolve
