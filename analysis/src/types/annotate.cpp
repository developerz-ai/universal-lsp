#include "analysis/types/annotate.hpp"

#include "analysis/parse/ts_handles.hpp"
#include "places.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {
namespace {

std::uint64_t key(extract::Span s) {
    return (std::uint64_t{s.begin} << 32U) | s.end;
}

/// The comments (extras of the grammar) of a tree, outermost only, in order:
/// listed in one walk the first time asked, then found by a binary search. A
/// lookup from the root per access passed every earlier declaration: N^2 for a
/// file of N.
class Comments {
public:
    explicit Comments(TSNode root) : root_(root) {}

    /// The end of the comment holding byte `at`, or `at` when none does.
    std::uint32_t skip(std::uint32_t at) {
        if (!listed_) {
            list();
        }
        auto it = std::ranges::upper_bound(spans_, at, {}, &extract::Span::begin);
        if (it == spans_.begin()) {
            return at;
        }
        --it;
        return at < it->end ? it->end : at;
    }

private:
    void list() {
        listed_ = true;
        parse::TreeCursor cursor(root_);
        for (;;) {
            const TSNode node = cursor.node();
            if (ts_node_is_extra(node)) {
                spans_.push_back(
                    {.begin = ts_node_start_byte(node), .end = ts_node_end_byte(node)});
            } else if (ts_tree_cursor_goto_first_child(cursor.get())) {
                continue;
            }
            while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
            }
        }
    }

    TSNode root_;
    bool listed_ = false;
    std::vector<extract::Span> spans_;
};

/// The first byte from `from` on that is no blank, none of `skip` and in no
/// comment, or the end of `source`.
std::size_t next_token(Comments& comments, std::string_view source, std::size_t from,
                       std::string_view skip) {
    std::size_t at = from;
    while (at < source.size()) {
        const char c = source[at];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            skip.find(c) != std::string_view::npos) {
            ++at;
            continue;
        }
        const auto past = comments.skip(static_cast<std::uint32_t>(at));
        if (past == at) {
            return at;
        }
        at = past;
    }
    return at;
}

/// A type this file declares under the name the rules give a value type
/// (`class Array`): the type engine names `[Int]` and that class alike, so a
/// site of the name is proven neither.
StringMap<bool> shadowed_values(const TypeRules& rules, const extract::FileFacts& facts) {
    StringMap<bool> values;
    if (!rules.array_type.empty()) {
        values.emplace(rules.array_type, true);
    }
    for (const auto& m : rules.mutating) {
        values.emplace(m.type, true);
    }
    StringMap<bool> shadowed;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto name = facts.str(facts.defs.name[d]);
        if (extract::names_type(facts.defs.kind[d]) && values.contains(name)) {
            shadowed.emplace(std::string(name), true);
        }
    }
    return shadowed;
}

/// The `TypeRules::mutating` row of `type` lists `method`.
bool changes_in_place(const TypeRules& rules, std::string_view type, std::string_view method) {
    return std::ranges::any_of(rules.mutating, [&](const MutatingRule& m) {
        return m.type == type && std::ranges::find(m.methods, method) != m.methods.end();
    });
}

/// `self.lines.append(l)` with `lines` of a value type whose `append` changes it in
/// place: the read of `lines` is a write. Proven three ways, or left a read: the
/// call's receiver has that type, the receiver is that very member read (the same
/// term, not a copy of it in a variable), and only `.`, `?`, `!` or comments
/// stand between the two names. No type of the file shares the value type's name.
void mutations(const FileTypes& types, extract::FileFacts& facts, Comments& comments,
               std::string_view source, const StringMap<bool>& shadowed) {
    if (types.rules().mutating.empty()) {
        return;
    }
    FlatMap<std::uint64_t, const Site*> receivers;
    FlatMap<TermId, const Site*> members;
    for (const auto& s : types.sites()) {
        if (s.kind == SiteKind::receiver) {
            receivers.emplace(key(s.span), &s);
        } else if (s.kind == SiteKind::member) {
            members.emplace(s.origin, &s);
        }
    }
    auto& refs = facts.refs;
    FlatMap<std::uint64_t, std::uint32_t> reads;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] == extract::RefContext::read) {
            reads.emplace(key(refs.range[r].bytes), r);
        }
    }
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto type =
            extract::wrapped(extract::written(facts.str(refs.receiver_type[r])).type).type;
        if (refs.context[r] != extract::RefContext::call ||
            refs.receiver_via[r] != extract::TypeVia::type || shadowed.contains(type) ||
            !changes_in_place(types.rules(), type, facts.str(refs.name[r]))) {
            continue;
        }
        const auto call = refs.range[r].bytes;
        const auto receiver = receivers.find(key(call));
        if (receiver == receivers.end()) {
            continue;
        }
        const auto member = members.find(receiver->second->origin);
        if (member == members.end() || member->second->span.end > call.begin) {
            continue;
        }
        if (next_token(comments, source, member->second->span.end, ".?!") != call.begin) {
            continue;
        }
        if (const auto read = reads.find(key(member->second->span)); read != reads.end()) {
            refs.context[read->second] = extract::RefContext::write;
        }
    }
}

/// `self.cache["a"] = 1` with `cache` proven of a class this file declares: the
/// subscript's setter runs on the object the property holds, which is read, not
/// written. A class of another file is no type this file tells from a struct, so
/// that write stays (facts.scm: arrays and dictionaries are values), and so does
/// one of a class named as a value type is (`class Array` beside `[Int]`).
void reference_subscripts(const FileTypes& types, extract::FileFacts& facts, Comments& comments,
                          std::string_view source, const StringMap<bool>& shadowed) {
    StringMap<bool> classes;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.kind[d] == extract::DefKind::class_ &&
            !shadowed.contains(facts.str(facts.defs.name[d]))) {
            classes.emplace(std::string(facts.str(facts.defs.name[d])), true);
            classes.emplace(std::string(facts.str(facts.defs.qualified_name[d])), true);
        }
    }
    if (classes.empty()) {
        return;
    }
    FlatMap<std::uint64_t, const Site*> values; // the property's own type, at its name
    for (const auto& s : types.sites()) {
        if ((s.kind == SiteKind::member || s.kind == SiteKind::name) && types.readable(s)) {
            values.emplace(key(s.span), &s);
        }
    }
    auto& refs = facts.refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto span = refs.range[r].bytes;
        if (refs.context[r] != extract::RefContext::write) {
            continue;
        }
        const auto site = values.find(key(span));
        if (site == values.end() || !classes.contains(types.nominal_name(site->second->type))) {
            continue; // most writes: the comments are a walk of the whole tree
        }
        const auto after = next_token(comments, source, span.end, "?!");
        if (after != source.size() && source[after] == '[') {
            refs.context[r] = extract::RefContext::read;
        }
    }
}

/// The types declared in a class, a function or a namespace.
class LocalTypes {
public:
    LocalTypes(const TypeRules& rules, const extract::FileFacts& facts)
        : facts_(facts), in_classes_(classes_scope_types(rules.style)) {
        const bool c = facts.language == "c";
        const auto& defs = facts.defs;
        StringMap<std::uint32_t> named;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (!extract::names_type(defs.kind[d])) {
                continue;
            }
            const std::string name(facts.str(defs.name[d]));
            if (defs.parent[d] == extract::kNone ||
                defs.kind[defs.parent[d]] == extract::DefKind::module) {
                top_.insert(name);
            }
            if (defs.parent[d] == extract::kNone) {
                continue;
            }
            // Ruby's names say their module. A class of a C# or PHP namespace is the file's.
            const auto parent = defs.parent[d];
            if (c ||
                (rules.nested_types.empty() && defs.kind[parent] != extract::DefKind::module)) {
                const auto around = c ? kEverywhere : defs.range[parent].bytes;
                hide(name, around);
                hide(std::string(extract::kTag) + name, around);
            }
            const auto [same, first] =
                named.try_emplace(std::string(facts.str(defs.qualified_name[d])), d);
            if (first) {
                at_.emplace(defs.name_range[d].bytes.begin, d);
            } else {
                at_.erase(defs.name_range[same->second].bytes.begin);
            }
        }
        if (in_classes_) {
            places_.emplace(facts, [this](std::uint32_t at, std::string_view name) {
                return hidden(at, name);
            });
        }
    }

    /// The hint for a type that one of these is; empty for any other, and where a
    /// definition declares two of one name, which kLocalType cannot tell apart.
    std::string hint(const FileTypes& types, TermId type) const {
        const auto local = at_.find(types.declared_at(type));
        return local == at_.end()
                   ? std::string{}
                   : std::string(extract::kLocalType) +
                         std::string(facts_.str(facts_.defs.qualified_name[local->second]));
    }

    /// `hint`, whose first name is that of a type no scope declares, for a lookup from byte
    /// `at`: the file's (kFileType) where one of these has the name. In a class that has a
    /// type of the name, and a file that has none, kUndecided: another file's, or this one.
    /// A name written in another place than `in`, the definition around `at`, says which (Places).
    std::string seen_from(std::uint32_t at, std::uint32_t in, std::string hint) const {
        const auto whole = std::string_view(hint).substr(0, hint.find(' '));
        const auto name = extract::wrapped(whole).type;
        // `Option<Row>`: what is around the argument is lost where `Row` is one of these.
        for (auto given = extract::wrapped(whole).argument; !given.empty();
             given = extract::wrapped(given).argument) {
            given = given.substr(0, extract::first_step(given));
            if (hidden(at, extract::wrapped(given).type)) {
                return std::string(extract::kUndecided);
            }
        }
        if (!hidden(at, name)) {
            return places_ ? places_->seen_from(in, std::move(hint)) : hint;
        }
        return in_classes_ && !top_.contains(name) ? std::string(extract::kUndecided)
                                                   : std::string(extract::kFileType) + hint;
    }

private:
    static constexpr extract::Span kEverywhere{.begin = 0, .end = extract::kNone};

    bool hidden(std::uint32_t at, std::string_view name) const {
        const auto hides = hides_.find(name);
        if (hides == hides_.end()) {
            return false;
        }
        const auto after = std::ranges::upper_bound(hides->second, at, {}, &extract::Span::begin);
        return after != hides->second.begin() && at < std::prev(after)->end;
    }

    /// Definitions come in document order, one inside another or after it: the outermost stay.
    void hide(const std::string& name, extract::Span around) {
        auto& spans = hides_[name];
        if (spans.empty() || around.begin >= spans.back().end) {
            spans.push_back(around);
        }
    }

    const extract::FileFacts& facts_;
    FlatMap<std::uint32_t, std::uint32_t> at_; // by where their names stand
    StringMap<std::vector<extract::Span>> hides_;
    std::set<std::string, std::less<>> top_; // the types of the file or of a namespace in it
    bool in_classes_;
    std::optional<Places> places_; // of a language whose classes scope types
};

/// The type a hint says a value of `type` has: its name, or a path that leads there. `at` is in
/// definition `in`.
std::string hint_of(const FileTypes& types, const LocalTypes& locals, TermId type, std::uint32_t at,
                    std::uint32_t in) {
    if (auto name = types.hint(type); !name.empty()) {
        return locals.seen_from(at, in, std::move(name));
    }
    if (auto local = locals.hint(types, type); !local.empty()) {
        return local;
    }
    if (const auto callee = types.external_callee(type); !callee.empty()) {
        return std::string(callee) + "()";
    }
    auto path = types.foreign_path(type, true);
    return path.empty() ? path : locals.seen_from(at, in, std::move(path));
}

/// Defs::receiver of each method in an object literal: the type the literal is written for.
void implemented(const FileTypes& types, const LocalTypes& locals, extract::FileFacts& facts,
                 const std::function<extract::StrRef(std::string_view)>& add) {
    if (types.implemented().empty()) {
        return;
    }
    FlatMap<std::uint64_t, std::uint32_t> methods;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.kind[d] == extract::DefKind::method) {
            methods.emplace(key(facts.defs.name_range[d].bytes), d);
        }
    }
    for (const auto& each : types.implemented()) {
        const auto method = methods.find(key(each.name));
        if (method == methods.end()) {
            continue;
        }
        const auto hint = hint_of(types, locals, each.type, each.name.begin, method->second);
        if (hint.empty() || hint == extract::kUndecided || hint.starts_with(extract::kInPlace)) {
            continue; // one written in place: its members are no type's, to be implemented
        }
        facts.defs.receiver.resize(facts.defs.size());
        facts.defs.receiver[method->second] = add(hint);
    }
}

} // namespace

void annotate(const FileTypes& types, extract::FileFacts& facts, TSNode root,
              std::string_view source) {
    if (types.exhausted()) {
        return; // nothing is trusted: the columns stay empty
    }
    FlatMap<std::uint64_t, const Site*> receivers;
    FlatMap<std::uint64_t, const Site*> defs;
    for (const auto& s : types.sites()) {
        if (!types.readable(s)) {
            continue;
        }
        if (s.kind == SiteKind::receiver || s.kind == SiteKind::undecided) {
            receivers.emplace(key(s.span), &s);
        } else if (s.kind == SiteKind::def_type) {
            defs.emplace(key(s.span), &s);
        }
    }
    StringMap<extract::StrRef> added;
    auto add = [&](std::string_view text) {
        if (const auto it = added.find(text); it != added.end()) {
            return it->second;
        }
        const extract::StrRef ref{.offset = static_cast<std::uint32_t>(facts.strings.size()),
                                  .length = static_cast<std::uint32_t>(text.size())};
        facts.strings.append(text);
        added.emplace(std::string(text), ref);
        return ref;
    };
    auto& refs = facts.refs;
    const LocalTypes locals(types.rules(), facts);
    // `hint`, behind the members that its type rests on.
    const auto held = [&](const Site& s, std::string hint) {
        const auto on = types.rests_on(s.origin);
        return on.empty() ? std::move(hint) : std::string(extract::kHeld) + on + ";" + hint;
    };
    // `row grade()` of another file, `local:run.Row grade()` of a base of the `Row` in `run`.
    const auto elsewhere = [&](TermId type, bool itself = false) {
        return types.foreign_path(type, itself, locals.hint(types, types.foreign_base(type)));
    };
    // `Color.RED.label()`: read as the path of a type by its capital, and maybe a value's. Where
    // the type does not decide, the path does.
    const bool jvm = types.rules().style == Style::java || types.rules().style == Style::kotlin;
    const auto itself = [&](std::uint32_t r) { // extract::name_itself
        const auto on = facts.str(refs.receiver[r]);
        return types.rules().style == Style::typescript &&
               (on == extract::kObjectOfKey || on == "window");
    };
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.receiver[r].length == 0 || (refs.receiver_is_path[r] != 0 && !jvm) ||
            (refs.context[r] == extract::RefContext::inherit &&
             refs.receiver_type[r].length != 0)) { // what Ruby's `C.include(Web::M)` is made into
            continue;
        }
        const auto it = receivers.find(key(refs.range[r].bytes));
        const bool as_path = refs.receiver_is_path[r] != 0;
        if (it != receivers.end() && it->second->kind == SiteKind::undecided && !as_path) {
            refs.receiver_type[r] = add(extract::kUndecided);
            refs.receiver_via[r] = extract::TypeVia::type;
            continue;
        }
        if (it == receivers.end() || types.null_answers(it->second->type)) {
            continue;
        }
        const auto at = refs.range[r].bytes.begin;
        const auto in = refs.enclosing[r];
        const auto say = [&](const std::string& hint, extract::TypeVia via) {
            if (as_path && hint == extract::kUndecided) {
                return;
            }
            refs.receiver_type[r] = add(held(*it->second, counted_from(facts, in, hint)));
            refs.receiver_via[r] = via;
        };
        const auto type = it->second->type;
        if (!types.nominal_name(type).empty()) {
            const auto hint = types.hint(type); // `run(0)`, what `run` takes: a path of one step
            say(locals.seen_from(at, in, hint), extract::taken(hint).callee.empty()
                                                    ? extract::TypeVia::type
                                                    : extract::TypeVia::member_path);
        } else if (const auto local = locals.hint(types, type); !local.empty()) {
            say(local, extract::TypeVia::type);
        } else if (const auto own = types.built_in(type); !own.empty()) {
            say(locals.seen_from(at, in, std::string(own)), extract::TypeVia::type);
        } else if (const auto callee = types.external_callee(type); !callee.empty()) {
            say(std::string(callee), extract::TypeVia::call_result);
        } else if (auto path = elsewhere(type, itself(r)); !path.empty()) {
            say(locals.seen_from(at, in, std::move(path)), extract::TypeVia::member_path);
        } else if (types.beside_import(facts.str(refs.receiver[r]), facts.str(refs.name[r]))) {
            say(std::string(extract::kUndecided), extract::TypeVia::type);
        }
    }
    auto& d = facts.defs;
    const bool c = facts.language == "c";
    const bool python = types.rules().style == Style::python;
    const bool typescript = types.rules().closed_classes;
    std::vector<std::uint32_t> providers;
    for (std::uint32_t t = 0; t < facts.tests.size(); ++t) {
        if (extract::provides(facts.tests.kind[t])) {
            providers.push_back(facts.tests.def[t]);
        }
    }
    std::ranges::sort(providers);
    for (std::uint32_t i = 0; i < d.size(); ++i) {
        const auto it = defs.find(key(d.name_range[i].bytes));
        if (it == defs.end() || types.null_answers(it->second->type)) {
            continue; // what is called on it may be nil's
        }
        // A constant is made once, by the class whose body writes it, as an enum's member is.
        const bool once =
            d.kind[i] == extract::DefKind::constant || d.kind[i] == extract::DefKind::enum_member;
        const auto type = it->second->type;
        // C's column says a typedef's struct as it is spelled.
        const auto seen = [&](std::string hint) {
            return c ? hint
                     : counted_from(
                           facts, i,
                           locals.seen_from(d.name_range[i].bytes.begin, i, std::move(hint)));
        };
        const auto say = [&](std::uint32_t row, const Site& site, std::string hint) {
            if (hint != extract::kUndecided) {
                d.type[row] = add(held(site, std::move(hint)));
            }
        };
        // Python: `box.held`, where a Repo wrote `box.held = self`, is of no Box.
        const auto self = types.self_of(type);
        const auto around = d.parent[i];
        if (!self.empty() && !once &&
            (!python || (around != extract::kNone && facts.str(d.name[around]) == self))) {
            d.type[i] = add(extract::kSelfType);
        } else if (auto name = types.hint(type); !name.empty()) {
            say(i, *it->second, seen(std::move(name)));
        } else if (const auto local = c ? std::string{} : locals.hint(types, type);
                   !local.empty()) {
            d.type[i] = add(held(*it->second, local));
        } else if (const auto callee = types.external_callee(type);
                   !callee.empty() &&
                   (python || typescript || std::ranges::binary_search(providers, i))) {
            // `store = Store()` with an imported class, `store = make()` with an imported function;
            // `return Store()` of what nobody calls.
            d.type[i] = add(held(*it->second, std::string(callee) + "()"));
        } else if (auto path = elsewhere(type); !path.empty()) {
            // Another file's members: the resolver walks them.
            say(i, *it->second, seen(std::move(path)));
        }
    }
    implemented(types, locals, facts, add);
    const auto shadowed = shadowed_values(types.rules(), facts);
    Comments comments(root);
    mutations(types, facts, comments, source, shadowed);
    reference_subscripts(types, facts, comments, source, shadowed);
}

} // namespace ulsp::analysis::types
