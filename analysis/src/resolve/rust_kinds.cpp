#include "rust_kinds.hpp"

#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::EdgeKind;

bool rust_accepts(RefContext context, DefKind kind) noexcept {
    const bool value = extract::holds_value(kind) && kind != DefKind::field;
    switch (context) {
    case RefContext::call: // `Shape::Circle(1)`, a constant that holds a function
        return value || (kind != DefKind::macro && accepts(context, kind));
    case RefContext::read:
        return kind != DefKind::module && accepts(context, kind);
    case RefContext::decorate:
        return false;
    default:
        return accepts(context, kind);
    }
}

bool rust_value_as_type(RefContext context, DefKind kind) noexcept {
    return (context == RefContext::type || context == RefContext::instantiate) &&
           (kind == DefKind::constant || kind == DefKind::enum_member);
}

bool rust_macro_name(RefContext context) noexcept {
    return context == RefContext::macro || context == RefContext::decorate;
}

bool rust_type_name(std::string_view name) noexcept {
    return !name.empty() && name.front() >= 'A' && name.front() <= 'Z' &&
           std::ranges::any_of(name, [](char c) { return c >= 'a' && c <= 'z'; });
}

EdgeKind rust_edge(EdgeKind edge, DefKind kind) noexcept {
    if (kind == DefKind::macro) {
        return EdgeKind::calls;
    }
    if ((kind == DefKind::constant || kind == DefKind::enum_member) && edge != EdgeKind::writes) {
        return EdgeKind::reads;
    }
    return extract::names_type(kind) && edge == EdgeKind::reads ? EdgeKind::references : edge;
}

} // namespace ulsp::analysis::resolve
