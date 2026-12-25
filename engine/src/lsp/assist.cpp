// L4: hover (the definition's signature and doc comment, plus the Tier 3
// type at the cursor when the language's type rules prove one — never a
// guess) and signatureHelp (the callee's signature span, the active argument by
// comma count).
#include "analysis/extract/doc_text.hpp"
#include "analysis/parse/children.hpp"
#include "engine/core/utf8.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <set>

namespace ulsp::lsp::detail {
namespace {

/// Whitespace runs folded to one space, at most `limit` bytes (whole characters).
std::string folded(std::string_view text, std::size_t limit = 300) {
    std::string out;
    bool space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = !out.empty();
            continue;
        }
        if (space) {
            out.push_back(' ');
            space = false;
        }
        out.push_back(c);
    }
    if (out.size() > limit) {
        out.resize(core::utf8::head(out, limit).size());
        out += "…";
    }
    return out;
}

std::string_view span_text(const DefPlace& at, analysis::extract::Span span) {
    const std::string_view text = at.text.locator->text();
    return span.empty() || span.end > text.size() ? std::string_view{}
                                                  : text.substr(span.begin, span.end - span.begin);
}

} // namespace

std::string signature_of(const DefPlace& at) {
    std::string_view sig = span_text(at, at.facts->defs.signature[at.def]);
    if (sig.empty()) {
        sig = span_text(at, at.whole);
        sig = sig.substr(0, sig.find('\n'));
    }
    return folded(sig);
}

namespace {

rpc::MutVal hover(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    const auto cursor = cursor_at(*view, view->facts(context.stop()), offset);
    rpc::MutDoc& out = context.out();
    const bool markdown = service.client().markdown;
    // Tier 3: the type at the cursor, when the rules prove one.
    std::optional<analysis::types::TypeAt> typed;
    if (const auto types = infer_types(*view, context.stop())) {
        typed = types->at(offset, view->text());
    }
    const std::string_view doc_language =
        view->language() == nullptr ? std::string_view{} : view->language()->id();
    auto answer = [&](const std::string& value, std::uint32_t begin, std::uint32_t end) {
        rpc::MutVal contents = out.object();
        out.set(contents, "kind", out.string(markdown ? "markdown" : "plaintext"));
        out.set(contents, "value", out.string(value));
        rpc::MutVal result = out.object();
        out.set(result, "contents", contents);
        out.set(result, "range", range_json(out, view->locator(), begin, end, service.encoding()));
        return result;
    };
    if (cursor) {
        Places places(service);
        const auto symbols = resolve(service, view, *cursor, context.stop());
        for (const Symbol& symbol : symbols) {
            const auto at = place(places, symbol, context.stop());
            if (!at || at->facts == nullptr) {
                continue; // a local, a parameter: no definition to show
            }
            const std::string language = at->facts->language;
            const std::string doc = analysis::extract::doc_text(
                span_text(*at, at->facts->defs.doc[at->def]), at->facts->language);
            std::string value;
            if (markdown) {
                value = "```" + language + "\n" + signature_of(*at) + "\n```";
            } else {
                value = signature_of(*at);
            }
            if (typed) {
                value += "\n\n" + type_section(*typed, doc_language, markdown);
            }
            if (!doc.empty()) {
                value += "\n\n" + doc;
            }
            if (!symbol.certain) {
                value += symbols.size() == 1
                             ? "\n\n(the only definition of the name: not proven to be meant)"
                             : "\n\n(one of " + std::to_string(symbols.size()) +
                                   " same-name definitions: not proven)";
            }
            return answer(value, cursor->begin, cursor->end);
        }
    }
    if (typed) {
        // A local, a parameter, a member of a record: no definition to show,
        // but a type the rules proved.
        return answer(type_section(*typed, doc_language, markdown), typed->span.begin,
                      typed->span.end);
    }
    if (const auto local = cursor
                               ? local_at(view, view->facts(context.stop()), offset, context.stop())
                               : std::nullopt) {
        // Of a type nothing says: the line that declares it.
        const auto declared = local->declaration();
        const std::string_view text = view->text();
        const auto line = text.rfind('\n', declared.begin) + 1; // npos + 1 is 0
        const std::string code = folded(text.substr(line, text.find('\n', declared.begin) - line));
        return answer(markdown ? "```" + std::string(doc_language) + "\n" + code + "\n```" : code,
                      local->span.begin, local->span.end);
    }
    return out.null();
}

/// Parameter labels of `signature`: its first parenthesised list split at
/// top-level commas.
std::vector<std::string> parameters(std::string_view signature) {
    std::vector<std::string> out;
    const std::size_t open = signature.find('(');
    if (open == std::string_view::npos) {
        return out;
    }
    int depth = 0;
    std::size_t start = open + 1;
    for (std::size_t i = open; i < signature.size(); ++i) {
        const char c = signature[i];
        const bool opens = c == '(' || c == '[' || c == '{' || c == '<';
        const bool closes = c == ')' || c == ']' || c == '}' || c == '>';
        depth += opens ? 1 : closes ? -1 : 0;
        if ((depth == 1 && c == ',') || (depth == 0 && c == ')')) {
            std::string label = folded(signature.substr(start, i - start));
            if (!label.empty()) {
                out.push_back(std::move(label));
            }
            start = i + 1;
        }
        if (depth == 0) {
            break;
        }
    }
    return out;
}

rpc::MutVal signature_help(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    rpc::MutDoc& out = context.out();
    const auto tree = view->tree();
    TSNode node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree.get()), offset, offset);
    for (; !ts_node_is_null(node); node = ts_node_parent(node)) {
        const std::string_view type = ts_node_type(node);
        if ((type.find("argument") != std::string_view::npos || type == "arguments") &&
            ts_node_start_byte(node) < offset) {
            break;
        }
    }
    if (ts_node_is_null(node)) {
        return out.null();
    }
    const TSNode call = ts_node_parent(node);
    const std::uint32_t args_start = ts_node_start_byte(node);
    const std::uint32_t call_start = ts_node_is_null(call) ? 0 : ts_node_start_byte(call);
    std::uint32_t active = 0;
    for (const TSNode child : analysis::parse::children(node)) {
        active += !ts_node_is_named(child) && std::string_view(ts_node_type(child)) == "," &&
                          ts_node_start_byte(child) < offset
                      ? 1U
                      : 0U;
    }
    const FileFacts& facts = view->facts(context.stop());
    std::optional<Cursor> callee;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto span =
            identifier_in(view->text(), facts.refs.range[r].bytes, facts.str(facts.refs.name[r]));
        if (span.begin >= call_start && span.end <= args_start &&
            (!callee || span.begin >= callee->begin)) {
            callee = Cursor{Cursor::Kind::reference,
                            r,
                            std::string(facts.str(facts.refs.name[r])),
                            span.begin,
                            span.end,
                            facts.refs.enclosing[r]};
        }
    }
    if (!callee) {
        return out.null();
    }
    Places places(service);
    rpc::MutVal signatures = out.array();
    std::set<std::string> seen;
    for (const Symbol& symbol : resolve(service, view, *callee, context.stop())) {
        const auto at = place(places, symbol, context.stop());
        if (!at || at->facts == nullptr || seen.size() >= 5) {
            continue;
        }
        const std::string label = signature_of(*at);
        if (!seen.insert(label).second) {
            continue;
        }
        rpc::MutVal params = out.array();
        for (const std::string& p : parameters(label)) {
            rpc::MutVal param = out.object();
            out.set(param, "label", out.string(p));
            out.push(params, param);
        }
        rpc::MutVal signature = out.object();
        out.set(signature, "label", out.string(label));
        out.set(signature, "parameters", params);
        if (const std::string doc = analysis::extract::doc_text(
                span_text(*at, at->facts->defs.doc[at->def]), at->facts->language);
            !doc.empty()) {
            out.set(signature, "documentation", out.string(doc));
        }
        out.push(signatures, signature);
    }
    if (seen.empty()) {
        return out.null();
    }
    rpc::MutVal result = out.object();
    out.set(result, "signatures", signatures);
    out.set(result, "activeSignature", out.integer(0));
    out.set(result, "activeParameter", out.integer(active));
    return result;
}

} // namespace

void advertise_assist(rpc::MutDoc& out, rpc::MutVal capabilities) {
    out.set(capabilities, "hoverProvider", out.boolean(true));
    rpc::MutVal signature = out.object();
    rpc::MutVal triggers = out.array();
    out.push(triggers, out.string("("));
    out.push(triggers, out.string(","));
    out.set(signature, "triggerCharacters", triggers);
    out.set(capabilities, "signatureHelpProvider", signature);
}

void register_assist(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(
        dispatcher, "textDocument/hover", Tier::structure,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return hover(service, c, v); });
    service.add_document_request(dispatcher, "textDocument/signatureHelp", Tier::structure,
                                 [&service](rpc::RequestContext& c, const ViewPtr& v) {
                                     return signature_help(service, c, v);
                                 });
}

} // namespace ulsp::lsp::detail
