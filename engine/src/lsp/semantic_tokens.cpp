// L2 semantic tokens: lsp::highlight (the plugin's highlights.scm) encoded for
// the wire. A token never spans lines: a multi-line one is split per line, which
// every client accepts whatever it says of `multilineTokenSupport`. `/delta`
// diffs the int arrays: one edit, common prefix and suffix kept.
#include "engine/lsp/highlight.hpp"
#include "lsp/features.hpp"

#include <algorithm>
#include <span>

namespace ulsp::lsp::detail {
namespace {

/// Highlights of `view` within bytes [from, to), one line each.
std::vector<Highlight> collect(const DocView& view, std::uint32_t from, std::uint32_t to,
                               const std::stop_token& stop) {
    const auto tree = view.tree();
    const auto& at = view.locator().lines();
    std::vector<Highlight> out;
    for (const Highlight& h : highlight({.language = view.language(),
                                         .registry = &view.registry(),
                                         .root = ts_tree_root_node(tree.get()),
                                         .source = view.text(),
                                         .from = from,
                                         .to = to,
                                         .stop = stop,
                                         .scan = &view.highlight_scan()})) {
        for (std::uint32_t begin = h.begin; begin < h.end;) {
            const auto line = at.line_of(core::ByteOffset{begin});
            const std::uint32_t line_end =
                at.line_start(line).value() + static_cast<std::uint32_t>(at.line_text(line).size());
            const std::uint32_t end = std::min(h.end, line_end);
            if (begin < end) {
                out.push_back({begin, end, h.style});
            }
            if (line.value() + 1 >= at.line_count()) {
                break;
            }
            begin = at.line_start(core::LineNo{line.value() + 1}).value();
        }
    }
    return out;
}

std::vector<std::uint32_t> encode(const DocView& view, const std::vector<Highlight>& tokens,
                                  text::PositionEncoding encoding) {
    std::vector<std::uint32_t> data;
    data.reserve(tokens.size() * 5);
    text::WirePosition last{0, 0};
    for (const Highlight& t : tokens) {
        const text::WirePosition start = view.locator().position(t.begin, encoding);
        const text::WirePosition end = view.locator().position(t.end, encoding);
        data.push_back(start.line - last.line);
        data.push_back(start.line == last.line ? start.character - last.character
                                               : start.character);
        data.push_back(end.character - start.character);
        data.push_back(t.style.type);
        data.push_back(t.style.modifiers);
        last = start;
    }
    return data;
}

rpc::MutVal int_array(rpc::MutDoc& out, std::span<const std::uint32_t> data) {
    rpc::MutVal array = out.array();
    for (const std::uint32_t v : data) {
        out.push(array, out.integer(v));
    }
    return array;
}

rpc::MutVal full(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto size = static_cast<std::uint32_t>(view->text().size());
    auto data = encode(*view, collect(*view, 0, size + 1, context.stop()), service.encoding());
    rpc::MutDoc& out = context.out();
    rpc::MutVal result = out.object();
    out.set(result, "data", int_array(out, data));
    out.set(result, "resultId", out.string(service.tokens().store(view->uri(), std::move(data))));
    return result;
}

rpc::MutVal delta(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::string_view previous_id = context.params().require("previousResultId").as_string();
    const auto previous = service.tokens().get(view->uri());
    if (!previous || previous->result_id != previous_id) {
        return full(service, context, view);
    }
    const auto size = static_cast<std::uint32_t>(view->text().size());
    auto data = encode(*view, collect(*view, 0, size + 1, context.stop()), service.encoding());
    const auto& old = previous->data;
    std::size_t prefix = 0;
    while (prefix < old.size() && prefix < data.size() && old[prefix] == data[prefix]) {
        ++prefix;
    }
    std::size_t suffix = 0;
    while (suffix < old.size() - prefix && suffix < data.size() - prefix &&
           old[old.size() - 1 - suffix] == data[data.size() - 1 - suffix]) {
        ++suffix;
    }
    rpc::MutDoc& out = context.out();
    rpc::MutVal edits = out.array();
    if (prefix != old.size() || prefix != data.size()) {
        rpc::MutVal edit = out.object();
        out.set(edit, "start", out.integer(static_cast<std::int64_t>(prefix)));
        out.set(edit, "deleteCount",
                out.integer(static_cast<std::int64_t>(old.size() - prefix - suffix)));
        out.set(edit, "data",
                int_array(out, std::span(data).subspan(prefix, data.size() - prefix - suffix)));
        out.push(edits, edit);
    }
    rpc::MutVal result = out.object();
    out.set(result, "edits", edits);
    out.set(result, "resultId", out.string(service.tokens().store(view->uri(), std::move(data))));
    return result;
}

rpc::MutVal range(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const rpc::JsonValue range = context.params().require("range");
    const std::uint32_t from =
        view->locator().offset(parse_position(range.require("start")), service.encoding());
    const std::uint32_t to =
        view->locator().offset(parse_position(range.require("end")), service.encoding());
    auto tokens = collect(*view, from, std::max(from, to), context.stop());
    rpc::MutDoc& out = context.out();
    rpc::MutVal result = out.object();
    out.set(result, "data", int_array(out, encode(*view, tokens, service.encoding())));
    return result;
}

} // namespace

void advertise_semantic_tokens(rpc::MutDoc& out, rpc::MutVal capabilities) {
    rpc::MutVal types = out.array();
    for (const std::string_view type : highlight_types()) {
        out.push(types, out.string(type));
    }
    rpc::MutVal modifiers = out.array();
    for (const std::string_view modifier : highlight_modifiers()) {
        out.push(modifiers, out.string(modifier));
    }
    rpc::MutVal legend = out.object();
    out.set(legend, "tokenTypes", types);
    out.set(legend, "tokenModifiers", modifiers);
    rpc::MutVal full_options = out.object();
    out.set(full_options, "delta", out.boolean(true));
    rpc::MutVal provider = out.object();
    out.set(provider, "legend", legend);
    out.set(provider, "full", full_options);
    out.set(provider, "range", out.boolean(true));
    out.set(capabilities, "semanticTokensProvider", provider);
}

void register_semantic_tokens(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(
        dispatcher, "textDocument/semanticTokens/full", Tier::syntax,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return full(service, c, v); });
    service.add_document_request(
        dispatcher, "textDocument/semanticTokens/full/delta", Tier::syntax,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return delta(service, c, v); });
    service.add_document_request(
        dispatcher, "textDocument/semanticTokens/range", Tier::syntax,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return range(service, c, v); });
}

} // namespace ulsp::lsp::detail
