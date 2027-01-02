#include "go_types.hpp"

#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types::detail {

using parse::type_of;

bool GoTypes::go() const {
    return walk_.rules_.style == Style::go;
}

TermId GoTypes::read(TSNode n, int depth) {
    auto& store = walk_.store_;
    const auto kind = go() ? type_of(n) : std::string_view{};
    const auto part = [&](const char* field) {
        return walk_.annotation(walk_.field(n, field), depth + 1);
    };
    if (kind == "channel_type") {
        const std::vector<TermId> held{part("value")};
        return store.nominal(store.intern(kGoChannel), held);
    }
    if (kind == "map_type") {
        const std::vector<TermId> held{part("key"), part("value")};
        return store.nominal(store.intern(kGoMap), held);
    }
    if (kind == "array_type" || kind == "implicit_length_array_type") {
        const std::vector<TermId> held{part("element")};
        return store.nominal(store.intern(walk_.rules_.array_type), held);
    }
    if (kind == "struct_type") {
        const auto members = walk_.named(ts_node_named_child(n, 0));
        // What it has by embedding a type, no field of it says: then it is not known at all.
        const bool told = !members.empty() && std::ranges::all_of(members, [&](TSNode m) {
            return !ts_node_is_null(walk_.field(m, "name"));
        });
        return told ? walk_.unnamed_.of_members(n, members, depth) : store.unknown();
    }
    return store.unknown();
}

TermId GoTypes::received(TSNode n, int depth) {
    if (!go() || walk_.text(walk_.field(n, "operator")) != "<-") {
        walk_.children(n, depth);
        return walk_.store_.unknown();
    }
    return walk_.unwrap(walk_.expr(walk_.field(n, "operand"), depth + 1), kGoReceive, n);
}

TermId GoTypes::alias(TSNode name, int depth) {
    const auto called = walk_.text(name);
    return go() && (walk_.parameter_hides(called) || walk_.lookup(called) == nullptr)
               ? walk_.named_type(called, depth)
               : kNoId;
}

TermId GoTypes::made(TSNode callee, std::span<const TSNode> arguments, int depth) {
    if (!go() || arguments.empty()) {
        return kNoId;
    }
    auto type = alias(callee, depth);
    if (type == kNoId && walk_.text(callee) == "make" && walk_.lookup("make") == nullptr) {
        // Given a type that is written out it is Go's own, whatever the package calls so.
        const auto kind = type_of(arguments.front());
        const bool written = kind == "channel_type" || kind == "map_type" || kind == "slice_type";
        type = written ? walk_.annotation(arguments.front(), depth + 1) : kNoId;
    }
    for (const auto a : type == kNoId ? std::span<const TSNode>{} : arguments) {
        (void)walk_.expr(a, depth + 1);
    }
    return type;
}

bool GoTypes::gives(TSNode n, int depth) {
    const auto kind = go() ? type_of(n) : std::string_view{};
    const bool loop = kind == "range_clause";
    if (!loop && kind != "receive_statement") {
        return false;
    }
    const auto names = walk_.named(walk_.field(n, "left"));
    // What stands right is read before the names exist.
    const auto value = walk_.expr(walk_.field(n, "right"), depth + 1);
    std::vector<TermId> given{value};
    if (loop && names.size() == 1) { // an index, a key, or what a channel gives
        given = {walk_.unwrap(value, kGoRange, n)};
    } else if (loop) {
        given = {walk_.store_.unknown(), walk_.element_of(value, n, kLoopStep)};
    }
    const auto parts = walk_.all(n);
    const bool declares =
        std::ranges::any_of(parts, [](const Child& c) { return type_of(c.node) == ":="; });
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto* r = walk_.rule(names[i]);
        if (!declares) { // `for _, o = range pods`: an `Object` holds a `Pod` and stays one
            (void)walk_.expr(names[i], depth + 1);
        } else if (i < given.size() && r != nullptr && r->role == Role::identifier) {
            walk_.declare_typed(names[i], given[i]);
        } else {
            walk_.declare_unknown(names[i]);
        }
    }
    return true;
}

void GoTypes::narrows(TSNode n, int depth) {
    const auto kind = go() ? type_of(n) : std::string_view{};
    if (kind != "type_case" && kind != "default_case") {
        return;
    }
    const auto names = walk_.field(parse::parent_of(n), "alias");
    const auto types = walk_.fields(n, "type");
    if (ts_node_is_null(names) || ts_node_named_child_count(names) != 1) {
        return;
    }
    const bool one = types.size() == 1 && walk_.text(types.front()) != "nil";
    walk_.declare(
        walk_.text(ts_node_named_child(names, 0)),
        {.type = one ? walk_.annotation(types.front(), depth + 1) : walk_.store_.unknown(),
         .annotated = true,
         .scheme = std::nullopt,
         .arity = kNoId});
}

void GoTypes::results(TSNode list, int depth) {
    if (!go() || type_of(list) != "parameter_list") {
        return;
    }
    for (const auto each : walk_.named(list)) {
        const auto type = walk_.annotation(walk_.field(each, "type"), depth + 1);
        for (const auto name : walk_.fields(each, "name")) {
            walk_.declare_typed(name, type);
        }
    }
}

void GoTypes::beside(TSNode n, const NodeRule& r, Sym klass, TermId first) {
    const auto names = go() ? walk_.fields(n, r.name) : std::vector<TSNode>{};
    for (std::size_t i = 1; i < names.size(); ++i) {
        const auto other =
            slot(walk_.solver_, klass, walk_.store_.intern(walk_.text(names[i])), false);
        walk_.equal(other, first, names[i], "class.field");
        walk_.site(names[i], SiteKind::name, other);
        walk_.site(names[i], SiteKind::def_type, other);
    }
}

} // namespace ulsp::analysis::types::detail
