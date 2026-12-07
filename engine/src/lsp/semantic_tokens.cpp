// L2 semantic tokens from each grammar's highlights.scm: a capture's dotted
// name maps to the standard LSP token type (and modifiers) of its longest
// known prefix — `@function.method.builtin` is `method` + `defaultLibrary`.
// Captures the legend has no type for (punctuation, embedded) emit nothing.
//
// Tokens never overlap: the first pattern to capture a node wins it (the
// tree-sitter highlighter's rule), and a capture nested in an emitted token
// is dropped. Multi-line tokens split per line (no client multiline support
// is assumed). `/delta` diffs the int arrays: one edit, common prefix and
// suffix kept.
#include "analysis/parse/query_runner.hpp"
#include "lsp/features.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

using analysis::parse::CompiledQuery;
using analysis::parse::Language;

constexpr std::array<std::string_view, 24> token_types{
    "namespace",     "type",      "class",    "enum",     "interface",  "struct",
    "typeParameter", "parameter", "variable", "property", "enumMember", "event",
    "function",      "method",    "macro",    "keyword",  "modifier",   "comment",
    "string",        "number",    "regexp",   "operator", "decorator",  "label"};

constexpr std::array<std::string_view, 10> token_modifiers{
    "declaration", "definition", "readonly",     "static",        "deprecated",
    "abstract",    "async",      "modification", "documentation", "defaultLibrary"};

constexpr std::uint32_t type_index(std::string_view name) {
    for (std::uint32_t i = 0; i < token_types.size(); ++i) {
        if (token_types[i] == name) {
            return i;
        }
    }
    return 0;
}

constexpr std::uint32_t readonly = 1U << 2U;
constexpr std::uint32_t documentation = 1U << 8U;
constexpr std::uint32_t default_library = 1U << 9U;

struct Style {
    std::uint32_t type = 0;
    std::uint32_t modifiers = 0;
};

/// Capture prefix -> style; the longest prefix of a capture name wins.
struct Rule {
    std::string_view prefix;
    std::optional<Style> style; // nullopt: no token
};

const std::array<Rule, 37> rules{{
    {"comment", Style{type_index("comment"), 0}},
    {"comment.documentation", Style{type_index("comment"), documentation}},
    {"string", Style{type_index("string"), 0}},
    {"string.special.regex", Style{type_index("regexp"), 0}},
    {"string.special.symbol", Style{type_index("enumMember"), 0}},
    {"string.special.key", Style{type_index("property"), 0}},
    {"escape", Style{type_index("string"), 0}},
    {"text.literal", Style{type_index("string"), 0}},
    {"text.uri", Style{type_index("string"), 0}},
    {"text.title", Style{type_index("keyword"), 0}},
    {"text.reference", Style{type_index("variable"), 0}},
    {"number", Style{type_index("number"), 0}},
    {"boolean", Style{type_index("keyword"), 0}},
    {"constant", Style{type_index("variable"), readonly}},
    {"constant.builtin", Style{type_index("variable"), readonly | default_library}},
    {"keyword", Style{type_index("keyword"), 0}},
    {"conditional", Style{type_index("keyword"), 0}},
    {"repeat", Style{type_index("keyword"), 0}},
    {"preproc", Style{type_index("macro"), 0}},
    {"operator", Style{type_index("operator"), 0}},
    {"function", Style{type_index("function"), 0}},
    {"function.builtin", Style{type_index("function"), default_library}},
    {"function.method", Style{type_index("method"), 0}},
    {"function.method.builtin", Style{type_index("method"), default_library}},
    {"function.macro", Style{type_index("macro"), 0}},
    {"method", Style{type_index("method"), 0}},
    {"constructor", Style{type_index("class"), 0}},
    {"type", Style{type_index("type"), 0}},
    {"type.builtin", Style{type_index("type"), default_library}},
    {"variable", Style{type_index("variable"), 0}},
    {"variable.builtin", Style{type_index("variable"), default_library}},
    {"variable.parameter", Style{type_index("parameter"), 0}},
    {"parameter", Style{type_index("parameter"), 0}},
    {"property", Style{type_index("property"), 0}},
    {"field", Style{type_index("property"), 0}},
    {"attribute", Style{type_index("decorator"), 0}},
    {"label", Style{type_index("label"), 0}},
}};

std::optional<Style> style_of(std::string_view capture) {
    const Rule* best = nullptr;
    for (const Rule& rule : rules) {
        const bool match = capture == rule.prefix ||
                           (capture.starts_with(rule.prefix) && capture[rule.prefix.size()] == '.');
        if (match && (best == nullptr || rule.prefix.size() > best->prefix.size())) {
            best = &rule;
        }
    }
    return best == nullptr ? std::nullopt : best->style;
}

struct Highlighter {
    std::unique_ptr<CompiledQuery> query;     // null: the grammar ships no highlights.scm
    std::vector<std::optional<Style>> styles; // by capture id
};

/// Compiled once per language, on first use; shared read-only after.
const Highlighter& highlighter(const Language& language) {
    static std::mutex mutex;
    static std::map<const Language*, std::unique_ptr<Highlighter>> compiled;
    const std::scoped_lock lock(mutex);
    auto& slot = compiled[&language];
    if (!slot) {
        auto made = std::make_unique<Highlighter>();
        const std::string_view source = language.grammar().highlights_query;
        if (!source.empty()) {
            made->query = std::make_unique<CompiledQuery>(
                language.ts_language(), source, std::string(language.id()) + " highlights.scm");
            for (std::uint32_t id = 0; id < made->query->capture_count(); ++id) {
                made->styles.push_back(style_of(made->query->capture_name(id)));
            }
        }
        slot = std::move(made);
    }
    return *slot;
}

struct Token {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    Style style;
};

/// Non-overlapping single-line tokens of `view` within bytes [from, to).
std::vector<Token> collect(const DocView& view, std::uint32_t from, std::uint32_t to,
                           const std::stop_token& stop) {
    const Highlighter& h = highlighter(*view.language());
    std::vector<Token> raw;
    if (!h.query) {
        return raw;
    }
    const auto tree = view.tree();
    const analysis::parse::RunOptions options{
        .match_limit = 0xFFFF, .stop = stop, .locals = nullptr};
    const auto run =
        analysis::parse::run_query(*h.query, ts_tree_root_node(tree.get()), view.text(), options,
                                   [&](const analysis::parse::Match& match) {
                                       for (const auto& capture : match.captures) {
                                           const auto& style = h.styles[capture.id];
                                           const std::uint32_t begin =
                                               ts_node_start_byte(capture.node);
                                           const std::uint32_t end = ts_node_end_byte(capture.node);
                                           if (style && begin < end && end > from && begin < to) {
                                               raw.push_back({begin, end, *style});
                                           }
                                       }
                                   });
    if (run.cancelled) {
        throw core::Cancelled("lsp::semanticTokens", "request cancelled", "none");
    }
    // Outer first at one start; stable: the first pattern keeps a node.
    std::stable_sort(raw.begin(), raw.end(), [](const Token& a, const Token& b) {
        return std::tuple(a.begin, b.end) < std::tuple(b.begin, a.end);
    });
    std::vector<Token> tokens;
    std::uint32_t covered = 0;
    const Locator& at = view.locator();
    for (const Token& t : raw) {
        if (t.begin < covered) {
            continue; // nested in, or the same node as, an emitted token
        }
        covered = t.end;
        for (std::uint32_t begin = t.begin; begin < t.end;) {
            const auto line = at.lines().line_of(core::ByteOffset{begin});
            const std::uint32_t line_end =
                at.lines().line_start(line).value() +
                static_cast<std::uint32_t>(at.lines().line_text(line).size());
            const std::uint32_t end = std::min(t.end, line_end);
            if (begin < end) {
                tokens.push_back({begin, end, t.style});
            }
            if (line.value() + 1 >= at.lines().line_count()) {
                break;
            }
            begin = at.lines().line_start(core::LineNo{line.value() + 1}).value();
        }
    }
    return tokens;
}

std::vector<std::uint32_t> encode(const DocView& view, const std::vector<Token>& tokens,
                                  text::PositionEncoding encoding) {
    std::vector<std::uint32_t> data;
    data.reserve(tokens.size() * 5);
    text::WirePosition last{0, 0};
    for (const Token& t : tokens) {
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
    for (const std::string_view type : token_types) {
        out.push(types, out.string(type));
    }
    rpc::MutVal modifiers = out.array();
    for (const std::string_view modifier : token_modifiers) {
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
