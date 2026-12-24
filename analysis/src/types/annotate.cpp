#include "analysis/types/annotate.hpp"

#include "analysis/parse/ts_handles.hpp"

#include <algorithm>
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
        const auto type = facts.str(refs.receiver_type[r]);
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

/// C: the types functions declare.
struct LocalTypes {
    /// By where their names stand; none of a function that declares two of one name, which
    /// kLocalType cannot tell apart.
    FlatMap<std::uint32_t, std::uint32_t> at;
    /// As a hint names them (kFileType).
    StringMap<bool> names;
};

LocalTypes local_types(const extract::FileFacts& facts) {
    LocalTypes out;
    const auto& defs = facts.defs;
    StringMap<std::uint32_t> named;
    for (std::uint32_t d = 0; facts.language == "c" && d < defs.size(); ++d) {
        if (defs.parent[d] == extract::kNone || !extract::names_type(defs.kind[d])) {
            continue;
        }
        const std::string name(facts.str(defs.name[d]));
        out.names.emplace(name, true);
        out.names.emplace(std::string(extract::kTag) + name, true);
        const auto [same, first] =
            named.try_emplace(std::string(facts.str(defs.qualified_name[d])), d);
        if (first) {
            out.at.emplace(defs.name_range[d].bytes.begin, d);
        } else {
            out.at.erase(defs.name_range[same->second].bytes.begin);
        }
    }
    return out;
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
    const auto locals = local_types(facts);
    // `hint` starts with the name of a type of the file.
    const auto of_file = [&](const std::string& hint) {
        return locals.names.contains(std::string_view(hint).substr(0, hint.find(' ')))
                   ? std::string(extract::kFileType) + hint
                   : hint;
    };
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.receiver[r].length == 0 || refs.receiver_is_path[r] != 0 ||
            (refs.context[r] == extract::RefContext::inherit &&
             refs.receiver_type[r].length != 0)) { // what Ruby's `C.include(Web::M)` is made into
            continue;
        }
        const auto it = receivers.find(key(refs.range[r].bytes));
        if (it != receivers.end() && it->second->kind == SiteKind::undecided) {
            refs.receiver_type[r] = add(extract::kUndecided);
            refs.receiver_via[r] = extract::TypeVia::type;
            continue;
        }
        if (it == receivers.end() || types.null_answers(it->second->type)) {
            continue;
        }
        if (const auto name = types.nominal_name(it->second->type); !name.empty()) {
            refs.receiver_type[r] = add(of_file(name));
            refs.receiver_via[r] = extract::TypeVia::type;
        } else if (const auto local = locals.at.find(types.declared_at(it->second->type));
                   local != locals.at.end()) {
            const auto whole = facts.str(facts.defs.qualified_name[local->second]);
            refs.receiver_type[r] = add(std::string(extract::kLocalType) + std::string(whole));
            refs.receiver_via[r] = extract::TypeVia::type;
        } else if (const auto callee = types.external_callee(it->second->type); !callee.empty()) {
            refs.receiver_type[r] = add(callee);
            refs.receiver_via[r] = extract::TypeVia::call_result;
        } else if (const auto path = types.foreign_path(it->second->type); !path.empty()) {
            refs.receiver_type[r] = add(of_file(path));
            refs.receiver_via[r] = extract::TypeVia::member_path;
        }
    }
    auto& d = facts.defs;
    for (std::uint32_t i = 0; i < d.size(); ++i) {
        const auto it = defs.find(key(d.name_range[i].bytes));
        if (it == defs.end() || types.null_answers(it->second->type)) {
            continue; // what is called on it may be nil's
        }
        // A constant is made once, by the class whose body writes it, as an enum's member is.
        const bool once =
            d.kind[i] == extract::DefKind::constant || d.kind[i] == extract::DefKind::enum_member;
        if (types.is_self(it->second->type) && !once) {
            d.type[i] = add(extract::kSelfType);
        } else if (const auto name = types.nominal_name(it->second->type); !name.empty()) {
            d.type[i] = add(name);
        } else if (const auto path = types.foreign_path(it->second->type); !path.empty()) {
            d.type[i] = add(path); // another file's members: the resolver walks them
        }
    }
    const auto shadowed = shadowed_values(types.rules(), facts);
    Comments comments(root);
    mutations(types, facts, comments, source, shadowed);
    reference_subscripts(types, facts, comments, source, shadowed);
}

} // namespace ulsp::analysis::types
