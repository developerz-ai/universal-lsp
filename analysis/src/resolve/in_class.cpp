#include "lookup.hpp"

namespace ulsp::analysis::resolve {
namespace {

bool class_like(extract::DefKind kind) {
    return kind == extract::DefKind::class_ || kind == extract::DefKind::interface ||
           kind == extract::DefKind::type || kind == extract::DefKind::module;
}

} // namespace

bool in_class(const extract::FileFacts& facts, std::uint32_t def) {
    const auto parent = facts.defs.parent[def];
    return parent != extract::kNone && class_like(facts.defs.kind[parent]) &&
           facts.defs.kind[parent] != extract::DefKind::module;
}

} // namespace ulsp::analysis::resolve
