// L4 types (plan 101 slice 20): the Tier 3 type at the cursor for hover, with
// the constraints that explain it, and `textDocument/inlayHint` — `: T`
// after a name declared without an annotation. Inferred per request from the
// document's own tree; a language without type rules answers nothing, and an
// unknown type is never shown.
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/types/infer.hpp"
#include "lsp/features.hpp"

namespace ulsp::lsp::detail {
namespace {

rpc::MutVal inlay_hints(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    rpc::MutDoc& out = context.out();
    rpc::MutVal hints = out.array();
    const auto types = infer_types(*view, context.stop());
    if (!types) {
        return hints;
    }
    const rpc::JsonValue range = context.params().require("range");
    const std::uint32_t from =
        view->locator().offset(parse_position(range.require("start")), service.encoding());
    const std::uint32_t to =
        view->locator().offset(parse_position(range.require("end")), service.encoding());
    for (const auto& hint : types->hints(from, std::max(from, to))) {
        rpc::MutVal h = out.object();
        out.set(h, "position",
                position_json(out, view->locator().position(hint.offset, service.encoding())));
        out.set(h, "label", out.string(hint.label));
        out.set(h, "kind", out.integer(1)); // InlayHintKind.Type
        out.push(hints, h);
    }
    return hints;
}

} // namespace

std::unique_ptr<analysis::types::FileTypes> infer_types(const DocView& view,
                                                        const std::stop_token& stop) {
    if (view.language() == nullptr) {
        return nullptr;
    }
    const auto* index = view.language()->type_rules();
    const auto tree = view.tree();
    if (index == nullptr || tree == nullptr) {
        return nullptr;
    }
    // As in an extraction: a parent costs no walk from the root (not const: the thread moves its
    // cursor), and a file that takes longer than the limit has no type that is known.
    analysis::parse::ParentCache parents;
    analysis::parse::TimeLimit limit(analysis::parse::kMaxFileTime);
    auto types = analysis::types::infer(*index, ts_tree_root_node(tree.get()), view.text(),
                                        {.budget = analysis::types::kDefaultBudget, .stop = stop});
    if (stop.stop_requested()) {
        throw core::Cancelled("lsp::infer_types", "stop requested while inferring types",
                              "none: the request was cancelled or superseded");
    }
    return types;
}

std::string type_section(const analysis::types::TypeAt& at, std::string_view language,
                         bool markdown) {
    std::string out = markdown ? "```" + std::string(language) + "\n(type) " + at.type + "\n```"
                               : "(type) " + at.type;
    if (at.why.empty()) {
        return out;
    }
    out += markdown ? "\n\n*because:* " : "\n\nbecause: ";
    for (std::size_t i = 0; i < at.why.size(); ++i) {
        const auto& w = at.why[i].where;
        out += (i == 0 ? "" : " ← ") + at.why[i].detail + " at " + std::to_string(w.line + 1) +
               ":" + std::to_string(w.column + 1);
    }
    return out;
}

void advertise_types(rpc::MutDoc& out, rpc::MutVal capabilities) {
    out.set(capabilities, "inlayHintProvider", out.boolean(true));
}

void register_types(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(dispatcher, "textDocument/inlayHint", Tier::syntax,
                                 [&service](rpc::RequestContext& c, const ViewPtr& v) {
                                     return inlay_hints(service, c, v);
                                 });
}

} // namespace ulsp::lsp::detail
