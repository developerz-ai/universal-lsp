// What an editor calls each kind of symbol: one table a protocol enum, over the kinds of
// a definition. The switches have no `default`: a kind added to the list needs its answer.
#include "lsp/features.hpp"

namespace ulsp::lsp::detail {

using analysis::extract::DefKind;
using analysis::graph::NodeKind;

std::int64_t symbol_kind(DefKind kind) noexcept {
    switch (kind) {
    case DefKind::module:
        return 2;
    case DefKind::class_:
        return 5;
    case DefKind::struct_:
        return 23;
    case DefKind::interface:
        return 11;
    case DefKind::enum_:
        return 10;
    case DefKind::type: // the protocol has none for an alias: TypeParameter, as rust-analyzer
        return 26;
    case DefKind::function:
    case DefKind::macro:
    case DefKind::route:
        return 12;
    case DefKind::method:
        return 6;
    case DefKind::enum_member:
        return 22;
    case DefKind::constant:
        return 14;
    case DefKind::variable:
        return 13;
    case DefKind::field:
        return 8;
    case DefKind::section: // String: what a heading reads as in an outline
        return 15;
    }
    return 13;
}

std::int64_t symbol_kind(NodeKind kind) noexcept {
    const auto definition = analysis::graph::def_kind(kind);
    return definition ? symbol_kind(*definition) : 1; // File
}

std::int64_t completion_kind(DefKind kind) noexcept {
    switch (kind) {
    case DefKind::module:
        return 9;
    case DefKind::class_:
        return 7;
    case DefKind::struct_:
        return 22;
    case DefKind::interface:
        return 8;
    case DefKind::enum_:
        return 13;
    case DefKind::type: // as symbol_kind(): TypeParameter
        return 25;
    case DefKind::function:
    case DefKind::macro:
        return 3;
    case DefKind::method:
        return 2;
    case DefKind::enum_member:
        return 20;
    case DefKind::constant:
        return 21;
    case DefKind::variable:
        return 6;
    case DefKind::field:
        return 5;
    case DefKind::section:
    case DefKind::route:
        return 1;
    }
    return 1;
}

std::int64_t completion_kind(NodeKind kind) noexcept {
    const auto definition = analysis::graph::def_kind(kind);
    return definition ? completion_kind(*definition) : 17; // File
}

} // namespace ulsp::lsp::detail
