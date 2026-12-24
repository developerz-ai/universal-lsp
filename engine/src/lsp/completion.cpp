// L4 completion. Behind a member operator: the members of what is before it, and
// nothing when that is unknown (members.hpp). In an import: the modules the
// workspace knows. In a string or a comment: nothing. Anywhere else: the names in
// scope, the document's definitions, workspace symbols by prefix, the plugin's
// keywords and snippets — or the grammar's keyword tokens when the plugin declares
// none; either list narrowed to what the grammar accepts at the cursor (syntax.cpp).
#include "analysis/parse/parent_cache.hpp"
#include "analysis/resolve/family.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/queries.hpp"
#include "lsp/features.hpp"
#include "lsp/members.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <map>
#include <set>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;

/// An answer lists at most this many members or modules: a client filters as the user types.
constexpr std::size_t kMaxItems = 1000;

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

/// The end of the member operator that a name at `begin` follows, comments aside: `.`,
/// `?.`, `&.`, `->`, `::`, and Lua's `:`. `...name` and `1..n` have none.
std::optional<std::uint32_t> member_operator(const analysis::parse::Language& language, TSNode root,
                                             std::string_view text, std::uint32_t begin) {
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
    const bool member = before.ends_with("->") || before.ends_with("::") ||
                        (before.ends_with('.') && !before.ends_with("..")) ||
                        (before.ends_with(':') && language.rules().receivers.colon);
    return member ? std::optional(static_cast<std::uint32_t>(before.size())) : std::nullopt;
}

/// Whether `offset` is in a string's text or a comment: not in what a string
/// interpolates (`${x.}`), nor past the end of a string that has one.
bool in_text(TSNode root, std::string_view text, std::uint32_t offset) {
    const auto from = offset == 0 ? 0 : offset - 1;
    TSNode node = ts_node_descendant_for_byte_range(root, from, offset);
    for (; !ts_node_is_null(node); node = analysis::parse::parent_of(node)) {
        if (!ts_node_is_named(node)) {
            continue;
        }
        const std::string_view type = ts_node_type(node);
        const auto has = [&](std::string_view part) {
            return type.find(part) != std::string_view::npos;
        };
        const auto begin = ts_node_start_byte(node);
        const auto end = ts_node_end_byte(node);
        if (has("interpolat") && !has("string")) {
            return false;
        }
        if (has("substitution")) {
            return false;
        }
        // The text of a string ends where its closing quote starts: the string has both.
        if (has("comment") && begin < offset &&
            (offset < end || !text.substr(0, end).ends_with("*/"))) {
            return true;
        }
        if ((has("string") || has("char_literal") || has("character_literal") ||
             has("rune_literal") || has("heredoc_body") || has("quoted_content") ||
             type == "regex") &&
            begin < offset && offset < end) {
            return true;
        }
    }
    return false;
}

/// The module name being typed in an import: where it starts, and whether it is a
/// string's (`from "./ut"`).
struct ModuleWord {
    std::uint32_t begin = 0;
    bool quoted = false;
};

std::optional<ModuleWord> module_word(const DocView& view, std::uint32_t offset) {
    const std::string_view text = view.text();
    const auto line = text.rfind('\n', offset == 0 ? 0 : offset - 1) + 1; // npos + 1 is 0
    const auto written = text.substr(line, offset - line);
    const auto quote = written.find_last_of("\"'<");
    const bool quoted =
        quote != std::string_view::npos && std::ranges::count(written, written[quote]) % 2 == 1;
    const auto head = quoted ? written.substr(0, quote) : written;
    const auto first = head.find_first_not_of(" \t#");
    const auto word =
        first == std::string_view::npos
            ? std::string_view{}
            : head.substr(first).substr(0, head.substr(first).find_first_of(" \t(\"'"));
    constexpr std::array<std::string_view, 8> kLeaders{
        "import", "use", "using", "from", "alias", "require", "require_relative", "include"};
    const bool leads = std::ranges::find(kLeaders, word) != kLeaders.end();
    if (quoted) {
        // `import x from "`, `require("`, `const x = require("`, `#include <`.
        const auto trimmed = head.substr(0, head.find_last_not_of(" \t(") + 1);
        if (!leads && !trimmed.ends_with("from") && !trimmed.ends_with("require") &&
            !trimmed.ends_with("import")) {
            return std::nullopt;
        }
        return ModuleWord{static_cast<std::uint32_t>(line + quote + 1), true};
    }
    if (!leads) {
        return std::nullopt;
    }
    // One name behind the keyword: `import a.b`, `use crate::a`, `from pkg`.
    const auto at = written.find_last_of(" \t,") + 1; // npos + 1 is 0
    const auto between = written.substr(first + word.size(), at - first - word.size());
    if (at <= first + word.size() - 1 || at == 0 ||
        between.find_first_not_of(" \t") != std::string_view::npos) {
        return std::nullopt;
    }
    return ModuleWord{static_cast<std::uint32_t>(line + at), false};
}

class Items {
public:
    Items(rpc::MutDoc& out, std::string_view prefix)
        : out_(out), list_(out.array()), prefix_(prefix), seen_{std::string(prefix)} {}

    /// Null when `label` does not start with what is typed, or is there already.
    rpc::MutVal add(std::string_view label, std::int64_t kind, std::string_view detail) {
        if (!starts_with_folded(label, prefix_) || !seen_.emplace(label).second) {
            return nullptr;
        }
        rpc::MutVal item = out_.object();
        out_.set(item, "label", out_.string(label));
        out_.set(item, "kind", out_.integer(kind));
        if (!detail.empty()) {
            out_.set(item, "detail", out_.string(detail));
        }
        out_.push(list_, item);
        ++count_;
        return item;
    }

    std::size_t count() const { return count_; }

    rpc::MutVal result(bool incomplete) {
        rpc::MutVal result = out_.object();
        out_.set(result, "isIncomplete", out_.boolean(incomplete));
        out_.set(result, "items", list_);
        return result;
    }

private:
    rpc::MutDoc& out_;
    rpc::MutVal list_;
    std::string_view prefix_;
    std::set<std::string, std::less<>> seen_;
    std::size_t count_ = 0;
};

rpc::MutVal member_items(Service& service, rpc::RequestContext& context, const ViewPtr& view,
                         std::uint32_t behind, std::uint32_t offset, std::string_view prefix) {
    rpc::MutDoc& out = context.out();
    Items items(out, prefix);
    bool more = false;
    for (const Member& m : members_at(service, view, behind, offset, context.stop())) {
        if (items.count() == kMaxItems) {
            more = true;
            break;
        }
        const auto item = items.add(m.name, completion_kind(m.kind), m.detail);
        if (item != nullptr) {
            // A client sorts by this, as members_at does.
            std::array<char, 8> distance{};
            (void)std::snprintf(distance.data(), distance.size(), "%03u%c",
                                std::min(m.distance, 999U), m.name.starts_with('_') ? '1' : '0');
            out.set(item, "sortText", out.string(distance.data() + m.name));
        }
    }
    return items.result(more);
}

/// `./util` for `src/util.ts` from `src/main.ts`, by the directories between them.
std::string relative_module(std::string_view from, std::string_view to) {
    const auto target = core::path_from_utf8(to);
    const auto spec =
        core::path_to_utf8((target.parent_path() / target.stem())
                               .lexically_relative(core::path_from_utf8(from).parent_path()));
    return spec.starts_with("..") ? spec : "./" + spec;
}

/// The modules an import may name: those of the workspace's files of the language, as
/// they import them, and for a relative one the files themselves.
rpc::MutVal module_items(Service& service, rpc::RequestContext& context, const ViewPtr& view,
                         const ModuleWord& word, std::uint32_t offset) {
    rpc::MutDoc& out = context.out();
    const auto prefix = std::string_view(view->text()).substr(word.begin, offset - word.begin);
    Items items(out, prefix);
    const Context ctx = context_of(service, *view, context.stop());
    if (!ctx.snap) {
        return items.result(false);
    }
    std::set<std::string> modules;
    const auto family = analysis::resolve::family(view->language()->id());
    const bool relative = word.quoted && prefix.starts_with('.');
    for (const auto& record : ctx.snap->files()) {
        if (record->is_config() ||
            analysis::resolve::family(record->extracted->summary().language) != family) {
            continue;
        }
        if (relative) {
            if (record->path != ctx.relative) {
                modules.insert(relative_module(ctx.relative, record->path));
            }
            continue;
        }
        const FileFacts& facts = record->extracted->surface();
        for (const auto spec : facts.imports.spec) {
            const auto module = facts.str(spec);
            if (!module.empty() && !module.starts_with('.') && module.find('*') == module.npos) {
                modules.emplace(module);
            }
        }
    }
    bool more = false;
    for (const auto& module : modules) {
        if (items.count() == kMaxItems) {
            more = true;
            break;
        }
        const auto item = items.add(module, 9, {});
        if (item != nullptr) {
            // A client's word ends at a `/` or a `.`; the module does not.
            rpc::MutVal edit = out.object();
            out.set(edit, "range",
                    range_json(out, view->locator(), word.begin, offset, service.encoding()));
            out.set(edit, "newText", out.string(module));
            out.set(item, "textEdit", edit);
            out.set(item, "filterText", out.string(module));
        }
    }
    return items.result(more);
}

/// The variables a name at `begin` could mean, with the type its declaration gives one.
void variables(const DocView& view, const FileFacts& facts, std::uint32_t begin, Items& items,
               const std::stop_token& stop) {
    const auto* names = view.names(stop);
    if (names == nullptr) {
        return;
    }
    std::map<std::string_view, std::vector<std::uint32_t>> typed;
    for (std::uint32_t b = 0; b < facts.bindings.size(); ++b) {
        typed[facts.str(facts.bindings.name[b])].push_back(b);
    }
    std::map<std::uint32_t, DefKind> defined;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        defined.emplace(facts.defs.name_range[d].bytes.begin, facts.defs.kind[d]);
    }
    const auto enclosing = enclosing_def(facts, begin);
    for (const auto row : names->visible(begin)) {
        const auto& variable = names->variables()[row];
        std::string_view type;
        if (const auto rows = typed.find(variable.name); rows != typed.end()) {
            const auto seen = facts.binding_at(rows->second, enclosing, begin);
            type = seen.row ? facts.str(facts.bindings.type[*seen.row]) : std::string_view{};
        }
        const auto def = defined.find(variable.position);
        (void)items.add(variable.name,
                        completion_kind(def == defined.end() ? DefKind::variable : def->second),
                        type);
    }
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
    const auto tree = view->tree();
    const TSNode root = ts_tree_root_node(tree.get());
    if (const auto word = module_word(*view, offset)) {
        return module_items(service, context, view, *word, offset);
    }
    Items items(out, prefix);
    if (in_text(root, text, offset)) {
        return items.result(false);
    }
    if (const auto behind = member_operator(*view->language(), root, text, begin)) {
        return member_items(service, context, view, *behind, offset, prefix);
    }
    if (const auto asked = context.params().field("context");
        asked.present() && asked.field("triggerCharacter").present()) {
        return items.result(false); // the `>` of `a > b`, the `:` of `{a: b}`
    }
    const FileFacts& facts = view->facts(context.stop());
    // Variables first: where one is in scope, it hides a definition of its name.
    variables(*view, facts, begin, items, context.stop());
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        (void)items.add(facts.str(facts.defs.name[d]), completion_kind(facts.defs.kind[d]), {});
    }
    for (const auto name : facts.imports.bound_names) {
        (void)items.add(facts.str(name), 9, {});
    }
    bool incomplete = false;
    if (prefix.size() >= 2) {
        const Context ctx = context_of(service, *view, context.stop());
        if (ctx.snap) {
            constexpr std::size_t limit = 50;
            const auto hits = indexer::search(*ctx.snap, prefix, limit);
            incomplete = hits.size() >= limit;
            for (const auto& hit : hits) {
                const auto& table = ctx.snap->symbols();
                (void)items.add(table.name(hit.row), completion_kind(table.kind[hit.row]),
                                table.path(hit.row));
            }
        }
    }
    const plugin::CompletionRules& rules = view->language()->completion();
    // Only the keywords the grammar accepts here, where the tree can say.
    const auto here = keywords_accepted_at(*view->language(), root, text, begin);
    for (const std::string& keyword :
         rules.keywords.empty() ? grammar_keywords(*view->language()) : rules.keywords) {
        if (!here || here->offers(keyword)) {
            (void)items.add(keyword, 14, {});
        }
    }
    if (service.client().snippets) {
        for (const auto& snippet : rules.snippets) {
            if (const auto item = items.add(snippet.label, 15, snippet.detail); item != nullptr) {
                out.set(item, "insertText", out.string(snippet.body));
                out.set(item, "insertTextFormat", out.integer(2));
            }
        }
    }
    return items.result(incomplete);
}

} // namespace

void advertise_completion(rpc::MutDoc& out, rpc::MutVal capabilities) {
    rpc::MutVal complete = out.object();
    rpc::MutVal characters = out.array();
    // The last character of each member operator: `.`, `->`, `::`.
    for (const std::string_view character : {".", ">", ":"}) {
        out.push(characters, out.string(character));
    }
    out.set(complete, "triggerCharacters", characters);
    out.set(complete, "resolveProvider", out.boolean(false));
    out.set(capabilities, "completionProvider", complete);
}

void register_completion(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(
        dispatcher, "textDocument/completion", Tier::syntax,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return completion(service, c, v); });
}

} // namespace ulsp::lsp::detail
