// L4: hover (the definition's signature and doc comment, plus the Tier 3
// type at the cursor when the language's type rules prove one — never a
// guess), signatureHelp (the callee's
// signature span, the active argument by comma count) and completion
// (names visible in the document, workspace symbols by prefix, the plugin's
// keywords and snippets — or the grammar's keyword tokens when the plugin
// declares none).
#include "engine/index/queries.hpp"
#include "engine/plugin/registry.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;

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
        std::size_t cut = limit;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0U) == 0x80U) {
            --cut;
        }
        out.resize(cut);
        out += "…";
    }
    return out;
}

/// A doc comment without its markers (`///`, `/** */`, `#`, `--`, `"""`).
std::string doc_text(std::string_view raw) {
    std::string out;
    std::size_t start = 0;
    while (start <= raw.size()) {
        std::size_t end = raw.find('\n', start);
        if (end == std::string_view::npos) {
            end = raw.size();
        }
        std::string_view line = raw.substr(start, end - start);
        const auto trim = [&line] {
            while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
                line.remove_prefix(1);
            }
            while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) {
                line.remove_suffix(1);
            }
        };
        trim();
        for (const std::string_view mark :
             {"///", "//!", "/**", "/*", "//", "--", "\"\"\"", "'''", "#", "*"}) {
            if (line.starts_with(mark) && !line.starts_with("*/")) {
                line.remove_prefix(mark.size());
                break;
            }
        }
        for (const std::string_view mark : {"*/", "\"\"\"", "'''"}) {
            if (line.ends_with(mark)) {
                line.remove_suffix(mark.size());
            }
        }
        trim();
        if (!line.empty() || !out.empty()) {
            out.append(line).push_back('\n');
        }
        start = end + 1;
    }
    while (!out.empty() && out.back() == '\n') {
        out.pop_back();
    }
    return out;
}

std::string_view span_text(const DefPlace& at, analysis::extract::Span span) {
    const std::string_view text = at.text.locator->text();
    return span.empty() || span.end > text.size() ? std::string_view{}
                                                  : text.substr(span.begin, span.end - span.begin);
}

/// The definition's signature span, else the first line of its range.
std::string signature_of(const DefPlace& at) {
    std::string_view sig = span_text(at, at.facts->defs.signature[at.def]);
    if (sig.empty()) {
        sig = span_text(at, at.whole);
        sig = sig.substr(0, sig.find('\n'));
    }
    return folded(sig);
}

rpc::MutVal hover(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    const auto cursor = cursor_at(*view, view->facts(context.stop()), offset);
    rpc::MutDoc& out = context.out();
    const bool markdown = service.client().markdown;
    // Tier 3: the type at the cursor, when the rules prove one.
    std::optional<analysis::types::TypeAt> typed;
    if (const auto types = infer_types(*view, context.stop())) {
        typed = types->at(offset);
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
        for (const Symbol& symbol : resolve(service, view, *cursor, context.stop())) {
            const auto at = place(places, symbol, context.stop());
            if (!at || at->facts == nullptr) {
                continue; // a parameter or syntax-only declaration: no definition to show
            }
            const std::string language = at->facts->language;
            const std::string doc = doc_text(span_text(*at, at->facts->defs.doc[at->def]));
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
                value += "\n\n(one of several same-name definitions: not proven)";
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
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const TSNode child = ts_node_child(node, i);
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
        if (const std::string doc = doc_text(span_text(*at, at->facts->defs.doc[at->def]));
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

std::int64_t completion_kind(DefKind kind) noexcept {
    switch (kind) {
    case DefKind::function:
        return 3;
    case DefKind::method:
        return 2;
    case DefKind::class_:
        return 7;
    case DefKind::interface:
        return 8;
    case DefKind::module:
        return 9;
    case DefKind::type:
        return 22;
    case DefKind::constant:
        return 21;
    case DefKind::macro:
        return 3;
    case DefKind::variable:
        return 6;
    case DefKind::field:
        return 5;
    case DefKind::section:
        return 1;
    }
    return 1;
}

/// The official plugins' completion tables, loaded once.
const plugin::Registry& plugins() {
    static const plugin::Registry registry = [] {
        plugin::LoadOptions options;
        for (const auto& grammar : analysis::grammars()) {
            options.official_grammars.emplace_back(grammar.id);
        }
        return plugin::Registry(plugin::load_official_plugins(options), options.budget);
    }();
    return registry;
}

/// A grammar's keyword tokens: anonymous nodes spelled as lower-case words.
const std::vector<std::string>& grammar_keywords(const analysis::parse::Language& language) {
    static std::mutex mutex;
    static std::map<const analysis::parse::Language*, std::vector<std::string>> cache;
    const std::scoped_lock lock(mutex);
    auto [it, inserted] = cache.try_emplace(&language);
    if (inserted) {
        const TSLanguage* ts = language.ts_language();
        std::set<std::string> words;
        for (std::uint32_t i = 0; i < ts_language_symbol_count(ts); ++i) {
            const auto s = static_cast<TSSymbol>(i);
            const std::string_view name = ts_language_symbol_name(ts, s);
            const bool word = name.size() >= 2 && std::all_of(name.begin(), name.end(), [](char c) {
                                  return (c >= 'a' && c <= 'z') || c == '_';
                              });
            if (ts_language_symbol_type(ts, s) == TSSymbolTypeAnonymous && word) {
                words.emplace(name);
            }
        }
        it->second.assign(words.begin(), words.end());
    }
    return it->second;
}

bool starts_with_folded(std::string_view label, std::string_view prefix) {
    if (prefix.size() > label.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(label[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

/// Whether a name at `begin` follows `.`, `?.`, `->` or `::`, comments aside: a member,
/// which no variable of the name hides. `...name` is none.
bool member_access(TSNode root, std::string_view text, std::uint32_t begin) {
    constexpr std::string_view space = " \t\r\n";
    auto last = text.substr(0, begin).find_last_not_of(space); // npos + 1 is 0
    while (last != std::string_view::npos) {
        const auto at = static_cast<std::uint32_t>(last);
        const auto token = ts_node_descendant_for_byte_range(root, at, at + 1);
        if (!ts_node_is_extra(token)) {
            break;
        }
        last = text.substr(0, ts_node_start_byte(token)).find_last_not_of(space);
    }
    const auto before = text.substr(0, last + 1);
    return before.ends_with("->") || before.ends_with("::") ||
           (before.ends_with('.') && !before.ends_with(".."));
}

rpc::MutVal completion(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    const std::string_view text = view->text();
    std::uint32_t begin = offset;
    while (begin > 0 && (std::isalnum(static_cast<unsigned char>(text[begin - 1])) != 0 ||
                         text[begin - 1] == '_' || text[begin - 1] == '$')) {
        --begin;
    }
    const std::string_view prefix = text.substr(begin, offset - begin);
    rpc::MutDoc& out = context.out();
    rpc::MutVal items = out.array();
    std::set<std::string, std::less<>> seen{std::string(prefix)};
    const auto add = [&](std::string_view label, std::int64_t kind, std::string_view detail,
                         std::string_view snippet) {
        if (!starts_with_folded(label, prefix) || !seen.emplace(label).second) {
            return;
        }
        rpc::MutVal item = out.object();
        out.set(item, "label", out.string(label));
        out.set(item, "kind", out.integer(kind));
        if (!detail.empty()) {
            out.set(item, "detail", out.string(detail));
        }
        if (!snippet.empty()) {
            out.set(item, "insertText", out.string(snippet));
            out.set(item, "insertTextFormat", out.integer(2));
        }
        out.push(items, item);
    };
    const FileFacts& facts = view->facts(context.stop());
    const auto tree = view->tree();
    const bool member = member_access(ts_tree_root_node(tree.get()), text, begin);
    const auto field = [&facts](std::uint32_t binding) {
        const auto scope = facts.bindings.scope[binding];
        return scope != kNone && (facts.defs.kind[scope] == DefKind::class_ ||
                                  facts.defs.kind[scope] == DefKind::type);
    };
    // Variables first: where one is in scope, it hides a definition of its name.
    std::map<std::string_view, std::vector<std::uint32_t>> variables;
    for (std::uint32_t b = 0; b < facts.bindings.size(); ++b) {
        if (!member || field(b)) {
            variables[facts.str(facts.bindings.name[b])].push_back(b);
        }
    }
    const std::uint32_t enclosing = enclosing_def(facts, begin);
    for (const auto& [name, rows] : variables) {
        const auto visible = facts.binding_at(rows, enclosing, begin);
        if (!visible.visible) {
            continue;
        }
        add(name,
            completion_kind(field(visible.row.value_or(rows.front())) ? DefKind::field
                                                                      : DefKind::variable),
            visible.row ? facts.str(facts.bindings.type[*visible.row]) : std::string_view{}, {});
    }
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        add(facts.str(facts.defs.name[d]), completion_kind(facts.defs.kind[d]), {}, {});
    }
    for (std::uint32_t p = 0; p < facts.params.size() && !member; ++p) {
        const auto function = facts.defs.range[facts.params.owner[p]].bytes;
        if (function.begin <= offset && offset <= function.end) { // in scope at the cursor
            add(facts.str(facts.params.name[p]), completion_kind(DefKind::variable), {}, {});
        }
    }
    for (std::size_t i = 0; i < facts.imports.bound_names.size() && !member; ++i) {
        add(facts.str(facts.imports.bound_names[i]), 9, {}, {});
    }
    bool incomplete = false;
    if (prefix.size() >= 2) {
        const Context ctx = context_of(service, *view);
        if (ctx.snap) {
            constexpr std::size_t limit = 50;
            const auto hits = indexer::search(*ctx.snap, prefix, limit);
            incomplete = hits.size() >= limit;
            for (const auto& hit : hits) {
                const auto& table = ctx.snap->symbols();
                add(table.name(hit.row), symbol_kind(table.kind[hit.row]) == 6 ? 2 : 3,
                    table.path(hit.row), {});
            }
        }
    }
    const auto match = plugins().for_language(view->language()->id());
    const bool declared = match && !match->plugin->rules.completion.keywords.empty();
    for (const std::string& keyword : declared ? match->plugin->rules.completion.keywords
                                               : grammar_keywords(*view->language())) {
        add(keyword, 14, {}, {});
    }
    if (match && service.client().snippets) {
        for (const auto& snippet : match->plugin->rules.completion.snippets) {
            add(snippet.label, 15, snippet.detail, snippet.body);
        }
    }
    rpc::MutVal result = out.object();
    out.set(result, "isIncomplete", out.boolean(incomplete));
    out.set(result, "items", items);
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
    rpc::MutVal complete = out.object();
    rpc::MutVal characters = out.array();
    out.push(characters, out.string("."));
    out.set(complete, "triggerCharacters", characters);
    out.set(complete, "resolveProvider", out.boolean(false));
    out.set(capabilities, "completionProvider", complete);
}

void register_assist(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(
        dispatcher, "textDocument/hover", Tier::structure,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return hover(service, c, v); });
    service.add_document_request(dispatcher, "textDocument/signatureHelp", Tier::structure,
                                 [&service](rpc::RequestContext& c, const ViewPtr& v) {
                                     return signature_help(service, c, v);
                                 });
    service.add_document_request(
        dispatcher, "textDocument/completion", Tier::syntax,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return completion(service, c, v); });
}

} // namespace ulsp::lsp::detail
