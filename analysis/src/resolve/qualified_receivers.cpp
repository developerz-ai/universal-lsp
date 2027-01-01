// The type or module that a written path names, and what of it a name after that path means.
#include "companions.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "package_paths.hpp"
#include "provided_as.hpp"
#include "python_uses.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

// The entries of one file, when any are there: a qualified name is first
// looked for where its owner lives.
void prefer_file(std::vector<SymRef>& refs, FileId file) {
    if (std::ranges::any_of(refs, [file](SymRef r) { return r.file == file; })) {
        std::erase_if(refs, [file](SymRef r) { return r.file != file; });
    }
}

} // namespace

std::optional<SymRef> Lookup::owner_of(std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        if (extract::owns_members(defs.kind[p])) {
            return SymRef{file_, p};
        }
        if (self_.language == "cpp" && !facts_.receiver_of(p).empty()) {
            return cpp().fixture_class(p);
        }
        // A Swift extension's computed property, a Kotlin extension function, and all an
        // `impl` has in Rust: `const ALL: [Self; 1] = [Self::A];`.
        const bool extends =
            self_.language == "kotlin" && (defs.modifiers[p] & extract::modifier::receiver) != 0;
        if (!is_member(facts_, p) && defs.kind[p] != DefKind::function && !extends &&
            self_.language != "rust") {
            continue;
        }
        // An explicit qualifier names the owner when the nesting does not:
        // its prefix differs from the parent's qualified name.
        const auto q = facts_.str(defs.qualified_name[p]);
        // Before its own name, which may have a separator: `operator std::string`, Swift's `...`.
        const auto name = facts_.str(defs.name[p]);
        const auto front = q.substr(0, q.size() - (q.ends_with(name) ? name.size() : 0));
        const auto cut = front.rfind(self_.sep);
        const auto parent = defs.parent[p];
        const auto parent_q =
            parent == extract::kNone ? std::string_view{} : facts_.str(defs.qualified_name[parent]);
        // A module joins by its own separator: PHP's `Till::Shop\load` is in `Till::Shop`, a
        // namespace in a function, and says nothing of a `Till`.
        const bool nested = front.size() == parent_q.size() + self_.module_sep.size() &&
                            front.starts_with(parent_q) && front.ends_with(self_.module_sep);
        if (cut == std::string_view::npos || nested || q.substr(0, cut) == parent_q) {
            continue;
        }
        if (extends) {
            return extension_receiver(p); // its receiver as an import or an alias names it
        }
        const auto written = q.substr(0, cut);
        if (self_.language == "rust") {
            return rust_impl_type(p, written);
        }
        // Whoever asks, the class's own file too: another one of the name leaves nothing to tell
        // whose member it is. Also when nothing has the name yet: the class may still come.
        const auto last = written.rfind(self_.sep);
        consult(written.substr(last == std::string_view::npos ? 0 : last + self_.sep.size()));
        const bool cpp = self_.language == "cpp";
        const auto qsid = ws_.strings.find(written);
        if (!qsid) {
            continue;
        }
        std::vector<SymRef> owners;
        // `class X;` of a header is not the owner.
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ws_.candidates_examined.step();
            if (e.family == self_.family && extract::owns_members(e.kind) &&
                (!cpp || cpp_has_body(rec(e.ref.file).surface(), e.ref.def))) {
                owners.push_back(e.ref);
            }
        }
        prefer_file(owners, file_);
        if (self_.language == "swift" && owners.size() > 1) {
            consult(brought_by(ws_.files.path(file_))); // its imports say which, to other files too
            prefer_swift_module(owners);
        }
        if (owners.size() == 1) {
            return owners.front();
        }
    }
    return std::nullopt;
}

Outcome Lookup::qualified(std::string_view receiver, std::string_view name, RefContext context,
                          std::uint32_t enclosing) {
    consult(name); // the step of a type's path (`constructor`) is a name that no reference spells
    if (self_.language == "csharp" && !receiver.empty() && csharp_type_context(context)) {
        return csharp_written_type(std::string(receiver) + '.' + std::string(name), context,
                                   enclosing);
    }
    const auto& defs = facts_.defs;
    auto scope = enclosing;
    while (scope != extract::kNone && !extract::owns_members(defs.kind[scope])) {
        scope = defs.parent[scope];
    }
    // C#: `using A = B;` may be nearer than the namespace of `A.Desk`.
    const bool aliased = self_.language == "csharp" &&
                         detail::bound_by_import(ws_, file_, receiver, enclosing, consulted_);
    // `joint`: between the receiver and the name.
    const auto in = [&](std::string_view joint) {
        std::string q;
        if (scope != extract::kNone) {
            q = facts_.str(defs.qualified_name[scope]);
            q += defs.kind[scope] == DefKind::module ? self_.module_sep : self_.sep;
        }
        if (!receiver.empty()) {
            q += receiver;
            q += joint;
        }
        q += name;
        const auto reading = self_.language == "php" ? Reading::either : reading_;
        // Java's `Point::x` of `record Point(int x)`, which that field stands for.
        const auto takes = [&](const NameEntry& e) {
            return accepts(context, e.kind, reading) ||
                   (reading == Reading::method && makes_accessor(rec(e.ref.file), e.ref.def));
        };
        std::vector<SymRef> found;
        bool either = false;
        if (const auto qsid = ws_.strings.find(q)) {
            for (const auto& e : ws_.names.by_qname(*qsid)) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && reachable(e) && takes(e) &&
                    !constructor_unmeant(rec(e.ref.file), e.ref.def, context) &&
                    !PythonUses(*this).of_instances(e.ref)) {
                    if (self_.language == "csharp") {
                        const auto& there = rec(e.ref.file).surface().defs;
                        const auto parent = there.parent[e.ref.def];
                        if (parent != extract::kNone && extract::names_type(there.kind[parent])) {
                            continue; // the nominal path, not a display path, decides members
                        }
                    }
                    found.push_back(e.ref);
                }
            }
            if (self_.language == "ruby") {
                ruby().keep_asked(found);
            }
            if (reading == Reading::method) { // `x()` that the record writes is the one
                std::erase_if(found, [&](SymRef field) {
                    return makes_accessor(rec(field.file), field.def) &&
                           std::ranges::any_of(found, [&](SymRef m) {
                               return m.file == field.file &&
                                      takes_no_arguments(rec(m.file), m.def) &&
                                      rec(m.file).surface().defs.parent[m.def] ==
                                          rec(m.file).surface().defs.parent[field.def];
                           });
                });
            }
            either =
                self_.language == "csharp" && detail::csharp_either(ws_, file_, found, consulted_);
            if (!either) {
                prefer_file(found, file_);
            }
            // `Mapper.from()` of the one `Mapper` this file imports, whoever else has one.
            if (self_.unseen_names == extract::UnseenNames::package && found.size() > 1 &&
                !std::ranges::all_of(found, [&](SymRef t) { return unimported(t); })) {
                std::erase_if(found, [&](SymRef t) { return unimported(t); });
            }
            if (self_.language == "scala") {
                std::erase_if(found, [&](SymRef t) { return !Companions(ws_).reached_by_name(t); });
            }
            if (self_.language == "ruby" && ruby_constant(name)) {
                ruby().prefer_home(q, found);
            }
        }
        const bool seen = self_.language == "csharp"
                              ? either || detail::csharp_nearest(ws_, file_, found)
                          : self_.language == "swift" ? prefer_swift_module(found)
                                                      : true;
        if (self_.language == "swift") { // the labels of `Till.init(by: 1)` are part of its name
            Overloads(*this).prefer_taking(found);
        }
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        if (!seen || aliased ||
            (self_.language == "ruby" && scope == extract::kNone && ruby_constant(receiver) &&
             ruby().in_library(enclosing))) {
            o.demote(); // of a module or a project this file does not name; a gem's may be nearer
        }
        return o;
    };
    for (;;) {
        // Ruby: the ancestors of the class around it, before the top level.
        if (scope == extract::kNone && self_.language == "ruby") {
            if (auto o = ruby().inherited_path(receiver, name, context, enclosing);
                o.kind != Outcome::Kind::none) {
                return o;
            }
        }
        auto o = in(self_.sep);
        if (o.kind == Outcome::Kind::none && self_.module_sep != self_.sep) {
            o = in(self_.module_sep); // `Acme\area()`: the receiver is a namespace
        }
        // PHP reads a relative name in the current namespace and nowhere else.
        const bool last = scope == extract::kNone ||
                          (self_.language == "php" && defs.kind[scope] == DefKind::module);
        if (o.kind != Outcome::Kind::none || last) {
            return self_.language == "python" && !receiver.empty()
                       ? PythonUses(*this).held(std::move(o), receiver, context, enclosing)
                       : o;
        }
        do {
            scope = defs.parent[scope];
        } while (scope != extract::kNone && !extract::owns_members(defs.kind[scope]));
    }
}

Outcome Lookup::cpp_path(std::string_view receiver, std::string_view name, RefContext context,
                         std::uint32_t enclosing) {
    if (cpp_unheard(consult(name))) {
        return Outcome::park();
    }
    std::string space;
    const CppLookup::Site site{.offset = at_, .enclosing = enclosing};
    const bool hidden = cpp_hidden_head(cpp_join(receiver, name)) ||
                        cpp().macros(consult(name), context, site).expands;
    auto found = cpp().qualified(receiver, name, context, site, &space);
    if (!found.any() && context == RefContext::type) { // `Grid<a::kWidth>`, `using a::f;`
        found = cpp().qualified(receiver, name, RefContext::read, site);
    }
    if (found.any()) {
        found.uncertain = found.uncertain || hidden;
        return cpp().outcome(std::move(found), context);
    }
    // No include shows `name` there, or none shows the path. Spelled whole, a
    // qualified name still says which definition may be meant.
    auto o = space.empty() ? qualified(cpp_untemplated(receiver), name, context, enclosing)
                           : qualified(space, name, context, extract::kNone);
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked;
    }
    if (o.certain() &&
        (hidden || o.targets.front().file != file_ || cpp().excluded(o.targets.front(), at_))) {
        o.demote();
    }
    return o;
}

} // namespace ulsp::analysis::resolve
