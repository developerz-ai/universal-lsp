// L2: the document's own structure, from its tree and facts alone — no
// index, so these answer the moment a document opens. Also what its grammar
// accepts at a place (the parse table's lookahead set), for completion.
#include "analysis/parse/ts_handles.hpp"
#include "lsp/features.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <mutex>
#include <set>
#include <string_view>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::graph::NodeKind;

std::uint32_t line_of(const DocView& view, std::uint32_t byte) {
    const auto at = static_cast<std::uint32_t>(std::min<std::size_t>(byte, view.text().size()));
    return view.locator().lines().line_of(core::ByteOffset{at}).value();
}

rpc::MutVal document_symbols(rpc::MutDoc& out, const DocView& view, const FileFacts& facts,
                             text::PositionEncoding encoding, bool hierarchical) {
    rpc::MutVal roots = out.array();
    std::vector<rpc::MutVal> children(facts.defs.size(), nullptr);
    std::vector<rpc::MutVal> objects(facts.defs.size(), nullptr);
    const Locator& at = view.locator();
    for (std::size_t i = 0; i < facts.defs.size(); ++i) {
        const auto whole = facts.defs.range[i].bytes;
        const auto name = facts.defs.name_range[i].bytes;
        const std::uint32_t begin = std::min(whole.begin, name.begin);
        const std::uint32_t end = std::max(whole.end, name.end);
        rpc::MutVal symbol = out.object();
        out.set(symbol, "name", out.string(facts.str(facts.defs.name[i])));
        out.set(symbol, "kind", out.integer(symbol_kind(facts.defs.kind[i])));
        const std::uint32_t parent = facts.defs.parent[i];
        if (hierarchical) {
            out.set(symbol, "range", range_json(out, at, begin, end, encoding));
            out.set(symbol, "selectionRange", range_json(out, at, name.begin, name.end, encoding));
            objects[i] = symbol;
            if (parent == kNone || parent >= i) {
                out.push(roots, symbol);
                continue;
            }
            if (children[parent] == nullptr) {
                children[parent] = out.array();
                out.set(objects[parent], "children", children[parent]);
            }
            out.push(children[parent], symbol);
            continue;
        }
        out.set(symbol, "location", location_json(out, view.uri(), at, begin, end, encoding));
        if (parent != kNone && parent < i) {
            out.set(symbol, "containerName", out.string(facts.str(facts.defs.name[parent])));
        }
        out.push(roots, symbol);
    }
    return roots;
}

bool foldable_type(std::string_view type) {
    for (const std::string_view part :
         {"block", "body", "object", "array", "dictionary", "table", "list", "comment"}) {
        if (type.find(part) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

rpc::MutVal folding_ranges(rpc::MutDoc& out, const DocView& view, const FileFacts& facts,
                           const std::stop_token& stop) {
    // start line -> (end line, kind); the longest fold wins a start line.
    std::map<std::uint32_t, std::pair<std::uint32_t, std::string_view>> folds;
    const auto add = [&](std::uint32_t first, std::uint32_t last, std::string_view kind) {
        if (last <= first) {
            return;
        }
        auto [it, inserted] = folds.try_emplace(first, last, kind);
        if (!inserted && it->second.first < last) {
            it->second = {last, kind};
        }
    };
    for (std::size_t i = 0; i < facts.defs.size(); ++i) {
        const auto span = facts.defs.range[i].bytes;
        add(line_of(view, span.begin), line_of(view, span.end > 0 ? span.end - 1 : 0), "region");
    }
    for (std::size_t i = 0; i + 1 < facts.imports.size(); ++i) {
        const std::uint32_t first = line_of(view, facts.imports.range[i].bytes.begin);
        std::size_t j = i;
        while (j + 1 < facts.imports.size() &&
               line_of(view, facts.imports.range[j + 1].bytes.begin) <=
                   line_of(view, facts.imports.range[j].bytes.end) + 1) {
            ++j;
        }
        add(first, line_of(view, facts.imports.range[j].bytes.end), "imports");
        i = j;
    }
    if (const auto tree = view.tree()) {
        analysis::parse::TreeCursor cursor(ts_tree_root_node(tree.get()));
        bool descend = true;
        for (;;) {
            if (stop.stop_requested()) {
                throw core::Cancelled("lsp::foldingRange", "request cancelled", "none");
            }
            const TSNode node = cursor.node();
            if (descend && ts_node_is_named(node) && foldable_type(ts_node_type(node))) {
                const std::uint32_t end = ts_node_end_byte(node);
                const bool comment =
                    std::string_view(ts_node_type(node)).find("comment") != std::string_view::npos;
                add(line_of(view, ts_node_start_byte(node)), line_of(view, end > 0 ? end - 1 : 0),
                    comment ? "comment" : "region");
            }
            if (descend && ts_tree_cursor_goto_first_child(cursor.get())) {
                continue;
            }
            if (ts_tree_cursor_goto_next_sibling(cursor.get())) {
                descend = true;
                continue;
            }
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                break;
            }
            descend = false;
        }
    }
    rpc::MutVal ranges = out.array();
    for (const auto& [first, fold] : folds) {
        rpc::MutVal range = out.object();
        out.set(range, "startLine", out.integer(first));
        out.set(range, "endLine", out.integer(fold.first));
        if (fold.second != "region") {
            out.set(range, "kind", out.string(fold.second));
        }
        out.push(ranges, range);
    }
    return ranges;
}

rpc::MutVal selection_ranges(rpc::MutDoc& out, const DocView& view, const rpc::JsonValue& params,
                             text::PositionEncoding encoding) {
    const auto tree = view.tree();
    rpc::MutVal result = out.array();
    for (const rpc::JsonValue& position : params.require("positions").elements()) {
        const std::uint32_t offset = view.locator().offset(parse_position(position), encoding);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> chain; // innermost first
        TSNode node =
            ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()), offset, offset);
        for (; !ts_node_is_null(node); node = ts_node_parent(node)) {
            const std::pair span{ts_node_start_byte(node), ts_node_end_byte(node)};
            if (chain.empty() || chain.back() != span) {
                chain.push_back(span);
            }
        }
        if (chain.empty() ||
            chain.back() != std::pair<std::uint32_t, std::uint32_t>{
                                0, static_cast<std::uint32_t>(view.text().size())}) {
            chain.emplace_back(0, static_cast<std::uint32_t>(view.text().size()));
        }
        rpc::MutVal parent = nullptr;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            rpc::MutVal range = out.object();
            out.set(range, "range",
                    range_json(out, view.locator(), it->first, it->second, encoding));
            if (parent != nullptr) {
                out.set(range, "parent", parent);
            }
            parent = range;
        }
        out.push(result, parent);
    }
    return result;
}

} // namespace

std::int64_t symbol_kind(DefKind kind) noexcept {
    switch (kind) {
    case DefKind::function:
    case DefKind::macro:
        return 12;
    case DefKind::method:
        return 6;
    case DefKind::class_:
        return 5;
    case DefKind::interface:
        return 11;
    case DefKind::module:
        return 2;
    case DefKind::type:
        return 23;
    case DefKind::constant:
        return 14;
    case DefKind::variable:
        return 13;
    case DefKind::field:
        return 8;
    case DefKind::section:
        return 15;
    case DefKind::route:
        return 12;
    }
    return 13;
}

std::int64_t symbol_kind(NodeKind kind) noexcept {
    switch (kind) {
    case NodeKind::file:
        return 1;
    case NodeKind::module:
        return 2;
    case NodeKind::namespace_:
        return 3;
    case NodeKind::class_:
        return 5;
    case NodeKind::struct_:
    case NodeKind::type:
        return 23;
    case NodeKind::interface:
    case NodeKind::trait:
        return 11;
    case NodeKind::enum_:
        return 10;
    case NodeKind::enum_member:
        return 22;
    case NodeKind::function:
    case NodeKind::route:
    case NodeKind::test:
    case NodeKind::macro:
        return 12;
    case NodeKind::method:
        return 6;
    case NodeKind::field:
        return 8;
    case NodeKind::property:
        return 7;
    case NodeKind::constant:
        return 14;
    case NodeKind::variable:
        return 13;
    case NodeKind::type_alias:
        return 26;
    case NodeKind::doc_section:
        return 15;
    }
    return 13;
}

namespace {

// The alias every other tree-sitter owner has in analysis/parse/ts_handles.hpp.
using LookaheadHandle = core::Handle<TSLookaheadIterator, ts_lookahead_iterator_delete>;

/// What of a grammar the keyword lookahead reads, built once per language.
struct KeywordTable {
    std::vector<std::string> words;
    /// By symbol: a token no node shows (Python's newline, JavaScript's
    /// automatic semicolon). Where one may come next, what follows it is in a
    /// state the tree does not give.
    std::vector<bool> hidden_token;
};

const KeywordTable& keyword_table(const analysis::parse::Language& language) {
    static std::mutex mutex;
    static std::map<const analysis::parse::Language*, KeywordTable> cache;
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
        it->second.words.assign(words.begin(), words.end());
        // State 0 is the error state: it recovers on every token and has no
        // goto, so its lookahead set is exactly the grammar's tokens.
        it->second.hidden_token.resize(ts_language_symbol_count(ts));
        const LookaheadHandle tokens(ts_lookahead_iterator_new(ts, 0));
        while (tokens && ts_lookahead_iterator_next(tokens.get())) {
            const TSSymbol s = ts_lookahead_iterator_current_symbol(tokens.get());
            it->second.hidden_token[s] =
                s != 0 && ts_language_symbol_type(ts, s) == TSSymbolTypeAuxiliary; // 0: the end
        }
    }
    return it->second;
}

/// Whether an ERROR node overlaps bytes [from, to], or a MISSING token sits in them.
bool recovered_within(TSNode root, std::uint32_t from, std::uint32_t to) {
    analysis::parse::TreeCursor cursor(root);
    for (;;) {
        const TSNode node = cursor.node();
        const bool near = ts_node_start_byte(node) <= to && ts_node_end_byte(node) >= from;
        if (near && (ts_node_is_error(node) || ts_node_is_missing(node))) {
            return true;
        }
        if (near && ts_node_has_error(node) && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return false;
            }
        }
    }
}

} // namespace

const std::vector<std::string>& grammar_keywords(const analysis::parse::Language& language) {
    return keyword_table(language).words;
}

std::optional<KeywordFilter> keywords_accepted_at(const analysis::parse::Language& language,
                                                  TSNode root, std::string_view text,
                                                  std::uint32_t begin) {
    const auto last = text.substr(0, begin).find_last_not_of(" \t\r\n");
    if (last == std::string_view::npos) {
        return std::nullopt;
    }
    const auto at = static_cast<std::uint32_t>(last);
    const TSNode leaf = ts_node_descendant_for_byte_range(root, at, at + 1);
    // Not a token (text a node keeps to itself), or one the cursor is inside.
    if (ts_node_child_count(leaf) > 0 || ts_node_end_byte(leaf) > begin) {
        return std::nullopt;
    }
    // A cursor on a later line, with recovery between the token and the
    // word being typed: the line above may only be unfinished (`int x = 1`
    // with no `;`), and its state admits nothing that starts a statement. On
    // one line the state is what the parser had before anything went wrong.
    std::uint32_t word_end = begin;
    while (word_end < text.size() &&
           (std::isalnum(static_cast<unsigned char>(text[word_end])) != 0 ||
            text[word_end] == '_' || text[word_end] == '$')) {
        ++word_end;
    }
    if (text.substr(last, begin - last).find('\n') != text.npos &&
        recovered_within(root, ts_node_start_byte(leaf), word_end)) {
        return std::nullopt;
    }
    const TSStateId state = ts_node_next_parse_state(leaf);
    const TSLanguage* ts = language.ts_language();
    // 0: the token sits in an error, or was read where the parser reduced
    // before shifting it — tree-sitter keeps no state after it then.
    const LookaheadHandle valid(state == 0 ? nullptr : ts_lookahead_iterator_new(ts, state));
    if (!valid) {
        return std::nullopt;
    }
    const KeywordTable& table = keyword_table(language);
    KeywordFilter filter{&table.words, {}};
    while (ts_lookahead_iterator_next(valid.get())) {
        const TSSymbol s = ts_lookahead_iterator_current_symbol(valid.get());
        if (table.hidden_token[s]) {
            return std::nullopt;
        }
        if (ts_language_symbol_type(ts, s) == TSSymbolTypeAnonymous) {
            filter.accepted.emplace(ts_lookahead_iterator_current_symbol_name(valid.get()));
        }
    }
    return filter;
}

bool KeywordFilter::offers(std::string_view keyword) const {
    return accepted.contains(keyword) ||
           !std::binary_search(tokens->begin(), tokens->end(), keyword);
}

void advertise_syntax(rpc::MutDoc& out, rpc::MutVal capabilities) {
    out.set(capabilities, "documentSymbolProvider", out.boolean(true));
    out.set(capabilities, "foldingRangeProvider", out.boolean(true));
    out.set(capabilities, "selectionRangeProvider", out.boolean(true));
}

void register_syntax(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(dispatcher, "textDocument/documentSymbol", Tier::syntax,
                                 [&service](rpc::RequestContext& context, const ViewPtr& view) {
                                     return document_symbols(
                                         context.out(), *view, view->facts(context.stop()),
                                         service.encoding(), service.client().hierarchical_symbols);
                                 });
    service.add_document_request(dispatcher, "textDocument/foldingRange", Tier::syntax,
                                 [](rpc::RequestContext& context, const ViewPtr& view) {
                                     return folding_ranges(context.out(), *view,
                                                           view->facts(context.stop()),
                                                           context.stop());
                                 });
    service.add_document_request(dispatcher, "textDocument/selectionRange", Tier::syntax,
                                 [&service](rpc::RequestContext& context, const ViewPtr& view) {
                                     return selection_ranges(context.out(), *view, context.params(),
                                                             service.encoding());
                                 });
}

} // namespace ulsp::lsp::detail
