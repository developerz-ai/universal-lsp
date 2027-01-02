#include "base_order.hpp"
#include "cpp_paths.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "python_uses.hpp"
#include "ruby_lookup.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;
using extract::Visibility;

bool interface_member(const FileRecord& record, std::uint32_t member) {
    const auto& defs = record.surface().defs;
    const auto owner = defs.parent[member];
    return owner != extract::kNone && defs.kind[owner] == DefKind::interface;
}

/// TypeScript, JavaScript: `member` has the qualified name of one of class `owner`, and is of
/// another thing: two callbacks of a file each have a `Fake`, and what `const Till = make({ open()
/// {} })` is made of is nothing of the `interface Till` beside it.
bool of_a_namesake(const FileRecord& record, std::uint32_t owner, std::uint32_t member) {
    const auto& facts = record.surface();
    const auto of = facts.defs.parent[member];
    if (record.language == "csharp") {
        return of != owner;
    }
    if (record.unseen_names != extract::UnseenNames::es_module || of == owner ||
        of == extract::kNone) {
        return false;
    }
    const auto beside = [&](std::uint32_t type, std::uint32_t value) {
        const auto kind = facts.defs.kind[value];
        const auto of_type = facts.defs.kind[type];
        const auto same = extract::name_itself(facts.str(facts.defs.type[type]));
        return extract::names_type(of_type) && !extract::names_value(of_type) &&
               same != facts.str(facts.defs.name[value]) && // `type Till = typeof Till`
               (kind == DefKind::constant || kind == DefKind::variable);
    };
    return !facts.block_of(owner).empty() || !facts.block_of(of).empty() || beside(owner, of) ||
           beside(of, owner);
}

} // namespace

bool package_only(const FileRecord& r, std::uint32_t def) {
    return r.language == "java" && r.surface().defs.visibility[def] == Visibility::unspecified &&
           !interface_member(r, def);
}

bool Lookup::java_static_import_visible(SymRef member) const {
    const auto& declaring = rec(member.file);
    const auto visibility = declaring.surface().defs.visibility[member.def];
    return visibility != Visibility::private_ &&
           (self_.package == declaring.package ||
            (visibility != Visibility::protected_ && !package_only(declaring, member.def)));
}

std::vector<SymRef> Lookup::java_static_members(std::span<const FileId> files,
                                                std::string_view type, std::string_view name,
                                                extract::RefContext context) {
    const auto owner = consult(type.substr(type.rfind('.') + 1));
    const auto owner_visible = [&](FileId file, std::uint32_t row) {
        const auto& facts = rec(file).surface();
        for (; row != extract::kNone; row = facts.defs.parent[row]) {
            consult(facts.str(facts.defs.name[row]));
            if (!java_static_import_visible({file, row})) {
                return false;
            }
        }
        return true;
    };
    std::vector<SymRef> found;
    for (const auto file : files) {
        const auto& target = rec(file);
        for (const auto row : target.by_name.find(owner)) {
            ++ws_.candidates_examined;
            if (accepts(extract::RefContext::type, target.surface().defs.kind[row]) &&
                target.declares_import(type, row) && owner_visible(file, row)) {
                for (const auto member :
                     member_of({file, row}, name, context, member_depth_, true)) {
                    if (java_static_import_visible(member)) {
                        found.push_back(member);
                    }
                }
            }
        }
    }
    const auto of_files = SharedPackages(*this).of_file_classes(files, type, name, context);
    found.insert(found.end(), of_files.begin(), of_files.end());
    return found;
}

/// `get size() {}` and `set size(v) {}`, Python's `@property` and `@size.setter`: methods of the
/// property's name are what a read and a write of it run, and hide what a base has.
static bool names_accessors_alike(const FileRecord& r) {
    return r.unseen_names == extract::UnseenNames::es_module || r.language == "python";
}

/// Where `found` has a getter and something else of its name, what a read runs, or a write.
static void keep_accessors(Workspace& ws, std::vector<SymRef>& found, bool written) {
    const auto reads = [&](SymRef member) {
        const auto& defs = ws.records[member.file].surface().defs;
        return (defs.modifiers[member.def] & extract::modifier::getter) != 0;
    };
    if (std::ranges::any_of(found, reads) && !std::ranges::all_of(found, reads)) {
        std::erase_if(found, [&](SymRef member) { return reads(member) == written; });
    }
}

std::vector<SymRef> Lookup::direct_members(SymRef owner, std::string_view name, RefContext context,
                                           bool static_only) {
    // Whoever asks: a name that a type leads to (`App['scene']`, the `then` of what is awaited, a
    // `constructor`) is written in no reference of the file.
    const auto name_sid = consult(name);
    const auto& o = rec(owner.file);
    const auto& defs = o.surface().defs;
    std::vector<SymRef> local;
    const bool quoted = o.is_quoted(owner.def);
    if (o.unseen_names == extract::UnseenNames::package || quoted) {
        const bool elsewhere = !quoted && shares_packages(rec(ws_.speaker), o);
        const bool any = !static_only || (elsewhere && !marks_statics(o.language));
        for (const auto row : o.named_beside(owner.def, name_sid)) {
            ++ws_.candidates_examined;
            if (defs.parent[row] == owner.def && accepts(context, defs.kind[row], reading_) &&
                !constructor_unmeant(o, row, context) && (any || o.is_static(row))) {
                local.push_back({owner.file, row});
            }
        }
        return elsewhere ? SharedPackages(*this).members(owner, name, context, std::move(local))
                         : local;
    }
    std::string q(o.surface().str(defs.qualified_name[owner.def]));
    q += defs.kind[owner.def] == DefKind::module ? o.module_sep : o.sep;
    q += name;
    const auto qsid = ws_.strings.find(q);
    if (!qsid) {
        return {};
    }
    // Swift's `Event.moved(1)` makes the case `moved`, `Store.make(1)` calls what the
    // constant `make` holds.
    const bool calls_values = o.language == "swift" && context == RefContext::call;
    // Rust: a value's member is its field or, called, its method; no path leads to a
    // field, and what is written as a type can be a variant.
    const bool rust = o.language == "rust";
    const auto wanted = [&](DefKind kind) {
        if (rust && rust_value_) {
            return kind == (context == RefContext::call ? DefKind::method : DefKind::field);
        }
        if (rust) {
            return kind != DefKind::field &&
                   (rust_accepts(context, kind) || rust_value_as_type(context, kind));
        }
        return (o.members_only ? cpp_accepts(context, kind) : accepts(context, kind, reading_)) ||
               (calls_values && (kind == DefKind::enum_member || kind == DefKind::constant));
    };
    std::vector<SymRef> out_of_line;
    for (const auto& e : ws_.names.by_qname(*qsid)) {
        ++ws_.candidates_examined;
        const bool implicit_static = o.language == "csharp" && (e.kind == DefKind::constant ||
                                                                e.kind == DefKind::enum_member);
        const bool callable_field = o.language == "csharp" && o.callable_fields &&
                                    context == RefContext::call && may_hold_function(e.kind);
        if (e.family != o.family || (!wanted(e.kind) && !callable_field) ||
            (e.ref.file != owner.file && ws_.file_local(e)) ||
            constructor_unmeant(rec(e.ref.file), e.ref.def, context) ||
            (static_only && !implicit_static && !rec(e.ref.file).is_static(e.ref.def))) {
            continue;
        }
        if ((e.ref.file == owner.file && of_a_namesake(o, owner.def, e.ref.def)) ||
            passed_over(ws_, e.ref, side_, owner.file)) {
            continue;
        }
        if (e.ref.file == owner.file && detail::of_another_class(ws_, owner, e.ref, consulted_)) {
            continue;
        }
        if (o.members_only) {
            const auto& facts = rec(e.ref.file).surface();
            if (in_class(facts, e.ref.def)) {
                if (SymRef{e.ref.file, facts.defs.parent[e.ref.def]} != owner) {
                    continue;
                }
            } else if (e.kind != DefKind::method ||
                       (e.ref.file != owner.file &&
                        defs.visibility[owner.def] == extract::Visibility::file)) {
                continue;
            }
        }
        if (o.language == "csharp" && !csharp_same_owner(owner, e.ref)) {
            continue;
        }
        (e.ref.file == owner.file ? local : out_of_line).push_back(e.ref);
    }
    if (rust) { // an `impl` stands anywhere in the crate, whatever the type's own file has
        std::erase_if(out_of_line, [&](SymRef member) { return !rust_impl_of(member, owner); });
        local.insert(local.end(), out_of_line.begin(), out_of_line.end());
        prefer_inherent(local);
        return local;
    }
    // `open(url:)` in a part of it elsewhere, beside an `open(file:)` that is no such call.
    if (!local.empty() && (!detail::in_parts(o, owner.def) || Overloads(*this).any_takes(local))) {
        return local;
    }
    drop_of_another(out_of_line, owner);
    local.insert(local.end(), out_of_line.begin(), out_of_line.end());
    return local;
}

// A later direct base can precede a grandparent in Python's C3 order.
bool Lookup::ordered_python_member(std::string_view language, std::size_t parent_count, SymRef base,
                                   std::span<const SymRef> inherited) const {
    return language != "python" || parent_count < 2 ||
           std::ranges::all_of(inherited, [&](SymRef member) {
               return member.file == base.file &&
                      rec(member.file).surface().defs.parent[member.def] == base.def;
           });
}

std::vector<SymRef> Lookup::member_of(SymRef owner, std::string_view name, RefContext context,
                                      int depth, bool static_only) {
    auto found =
        find_member(owner, name, context, depth, static_only).value_or(std::vector<SymRef>{});
    keep_viable(found);
    return found;
}

std::optional<std::vector<SymRef>> Lookup::find_member(SymRef owner, std::string_view name,
                                                       RefContext context, int depth,
                                                       bool static_only) {
    if (rec(owner.file).language == "ruby") {
        return ruby().member(owner, name, context);
    }
    Asked<std::optional<std::vector<SymRef>>> asked;
    auto found = find_member(owner, name, context, depth, static_only, asked);
    if (reading_ == Reading::value && self_.language == "php" && (!found || found->empty())) {
        reading_ = Reading::either; // Laravel's `$user->posts` runs `posts()`
        Asked<std::optional<std::vector<SymRef>>> again;
        found = find_member(owner, name, context, depth, static_only, again);
        reading_ = Reading::value;
    }
    return found;
}

std::optional<std::vector<SymRef>>
Lookup::find_member(SymRef owner, std::string_view name, RefContext context, int depth,
                    bool static_only, Asked<std::optional<std::vector<SymRef>>>& asked) {
    const OpenClass open(ws_.classes_open);
    if (depth > kDeepestBase || open.too_deep()) {
        ++ws_.base_cycles;
        return std::nullopt;
    }
    ws_.candidates_examined.step(); // a class asked
    const auto& o = rec(owner.file);
    auto found = direct_members(owner, name, context, static_only);
    if (const bool written = context == RefContext::write;
        (written || context == RefContext::read) && names_accessors_alike(o)) {
        if (written && found.empty()) {
            found = direct_members(owner, name, RefContext::call, static_only);
        }
        keep_accessors(ws_, found, written);
    }
    // A method that cannot take the call hides none that it inherits.
    const Overloads overloads(*this);
    const bool calls = call_ != nullptr && context == RefContext::call;
    auto refused = calls ? overloads.set_aside(found) : std::vector<SymRef>{};
    // `p.x()` and `Point::x` of `record Point(int x)`, which has that method where it writes none:
    // before an interface that asks for an `x()`.
    if (o.language == "java" && (context == RefContext::call || reading_ == Reading::method) &&
        std::ranges::none_of(found,
                             [&](SymRef m) { return takes_no_arguments(rec(m.file), m.def); })) {
        const auto reading = std::exchange(reading_, Reading::value);
        const auto made = direct_members(owner, name, RefContext::read, static_only);
        reading_ = reading;
        std::ranges::copy_if(made, std::back_inserter(found), [&](SymRef member) {
            return makes_accessor(rec(member.file), member.def) &&
                   overloads.takes(member) == Tri::yes;
        });
    }
    // Kotlin: the extensions written on exactly this class are of its table too, beside
    // the member it declares or inherits, which they never hide; for Kotlin code alone.
    std::vector<SymRef> extended;
    if (rec(ws_.speaker).language == "kotlin" && !static_only) {
        auto own = receiver_members(owner, name, context);
        if (!own) {
            return std::nullopt;
        }
        extended = std::move(*own);
        std::erase_if(extended, [&](SymRef e) { return calls && overloads.takes(e) == Tri::no; });
    }
    const auto with_extended = [&extended](std::vector<SymRef> members) {
        members.insert(members.end(), extended.begin(), extended.end());
        return members;
    };
    const std::size_t declared = found.size();
    const bool java_overloads = static_only && o.language == "java" && context == RefContext::call;
    // A C# record parameter handed to its base is the base's member when one has it.
    const bool handed = !found.empty() && std::ranges::all_of(found, [&](SymRef member) {
        return (rec(member.file).surface().defs.modifiers[member.def] &
                extract::modifier::handed) != 0;
    });
    if (!found.empty() && !java_overloads && !handed) {
        return with_extended(std::move(found));
    }
    const BaseOrder order(*this, owner);
    if (o.language == "scala") {
        return order.linear(name, context, static_only, std::move(refused));
    }
    // Resolve bases in the owner's scope, including inherited static overloads.
    Lookup there(ws_, owner.file, o.surface(), consulted_, stems_);
    there.member_depth_ = depth + 1;
    const auto parents = order.rows();
    if (o.language == "csharp" && parents.size() + asked.size() > std::size_t{2} * kCandidateCap) {
        return std::nullopt;
    }
    bool gone = false;             // a base is not here, and none has been found to have it
    bool may_write = false;        // and it is more than an interface, which has no body for it
    std::vector<SymRef> asked_for; // by a trait or a mixin that does not write it
    bool hidden = false;           // and that one may have it before those behind it
    // An attribute that a Python class assigns is its own where no base here declares it.
    const bool assigned = handed && o.language == "python";
    for (const auto r : parents) {
        const auto base = there.proven_base(r).value_or(owner);
        const auto of_base = [&] {
            return find_member(base, name, context, depth + 1, static_only, asked);
        };
        auto inherited = base != owner ? once(asked, base, {}, of_base) : std::nullopt;
        if (assigned && (!inherited || !PythonUses(*this).declared(*inherited))) {
            continue;
        }
        if (!inherited) {
            if (auto own = overloads.past_library(refused); !own.empty()) {
                return with_extended(std::move(own));
            }
            // Keep known Java overloads; in ordered lookup an unknown base may shadow later ones.
            if (java_overloads) {
                continue;
            }
            gone = true;
            may_write = may_write || !o.base(r).implemented;
            hidden = hidden || order.hides(r);
            if (hidden && !guesses_past(o.language)) {
                return std::nullopt;
            }
            continue;
        }
        if (o.unseen_names == extract::UnseenNames::package) {
            std::erase_if(*inherited, [&](SymRef member) {
                return !inherits_jvm(o, rec(member.file), member.def);
            });
        }
        if (handed && !assigned) {
            std::erase_if(*inherited, [&](SymRef member) {
                return !supplies_property(rec(member.file), member.def);
            });
        }
        if (order.asks(r, *inherited)) {
            if (asked_for.empty()) {
                asked_for = std::move(*inherited);
            }
            continue;
        }
        if (inherited->empty()) {
            continue;
        }
        if (calls && !overloads.any_takes(*inherited)) {
            if (refused.empty()) {
                refused = std::move(*inherited);
            }
            continue;
        }
        if (hidden) {
            ws_.behind = std::move(*inherited);
            return std::nullopt;
        }
        if (java_overloads) {
            for (const auto member : *inherited) {
                if (std::ranges::none_of(std::span(found).first(declared), [&](SymRef local) {
                        return same_java_parameters(local, member) == Tri::yes;
                    })) {
                    found.push_back(member);
                }
            }
        } else {
            if (!ordered_python_member(o.language, parents.size(), base, *inherited)) {
                return assigned ? std::optional(std::move(found)) : std::nullopt;
            }
            return with_extended(overloads.above(refused, std::move(*inherited)));
        }
    }
    if (!asked_for.empty() && may_write) {
        ws_.behind = std::move(asked_for);
        return std::nullopt;
    }
    if (!asked_for.empty()) {
        return with_extended(std::move(asked_for));
    }
    if (gone && found.empty() && extended.empty()) {
        return std::nullopt;
    }
    return with_extended(found.empty() && extended.empty() && !refused.empty()
                             ? overloads.none_above(owner, name, std::move(refused))
                             : std::move(found));
}

} // namespace ulsp::analysis::resolve
