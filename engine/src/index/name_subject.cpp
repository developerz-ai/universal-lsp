#include "index/name_subject.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/operator_names.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/resolve/whole_names.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/base_names.hpp"
#include "index/elixir_aliases.hpp"
#include "index/name_kin.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <iterator>
#include <set>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::graph::names_type;
using analysis::graph::NodeKind;

bool hidden_by_another(const analysis::extract::FileFacts& facts, std::string_view name,
                       std::uint32_t at, std::span<const std::uint32_t> ours) {
    using analysis::extract::DefKind;
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (facts.str(defs.name[d]) != name || defs.kind[d] == DefKind::method ||
            defs.kind[d] == DefKind::field || !analysis::extract::given_alone(facts, d).empty()) {
            continue; // no bare name means a member
        }
        const auto seen = analysis::extract::seen_within(facts, d);
        if (seen.begin <= at && at < seen.end && std::ranges::find(ours, d) == ours.end()) {
            return true;
        }
    }
    return false;
}

std::string_view last_part(std::string_view chain) {
    const auto at = chain.find_last_of(".:\\> \t\r\n");
    return at == std::string_view::npos ? chain : chain.substr(at + 1);
}

std::string_view first_part(std::string_view chain) {
    return chain.substr(0, chain.find_first_of(".:?-!& \t\r\n"));
}

std::string_view owner_part(std::string_view qualified) {
    qualified = qualified.substr(0, analysis::extract::operator_in(qualified));
    const auto end = qualified.find_last_of(".:\\");
    if (end == std::string_view::npos) {
        return {};
    }
    const auto head = qualified.substr(0, qualified.find_last_not_of(".:\\", end) + 1);
    return last_part(head);
}

std::string_view template_part(std::string_view qualified) {
    if (!qualified.ends_with('>')) {
        return qualified;
    }
    int depth = 0;
    for (std::size_t i = qualified.size(); i-- > 0;) {
        depth += qualified[i] == '>' ? 1 : 0;
        depth -= qualified[i] == '<' ? 1 : 0;
        if (depth == 0) {
            return qualified.substr(0, i);
        }
    }
    return qualified; // `operator>`
}

bool enforces_private(std::string_view language) {
    return language == "typescript" || language == "tsx" || language == "java" ||
           language == "kotlin" || language == "csharp";
}

bool holds_anything(std::string_view language) {
    return language == "python" || language == "javascript" || language == "lua" ||
           language == "ruby" || language == "php";
}

bool fields_are_apart(std::string_view language) {
    constexpr std::array<std::string_view, 4> those{"java", "kotlin", "php", "rust"};
    return std::ranges::find(those, language) != those.end();
}

bool files_are_modules(std::string_view language) {
    return language == "python" || speech(language) == speech("typescript");
}

bool says_whole_names(std::string_view language) {
    constexpr std::array<std::string_view, 6> those{"java", "kotlin", "scala",
                                                    "php",  "csharp", "elixir"};
    return std::ranges::find(those, language) != those.end();
}

std::vector<Row> named_whole(const IndexSnapshot& snap, std::string_view name,
                             std::string_view language, std::string_view spec) {
    const auto& t = snap.symbols();
    std::vector<Row> out;
    spec = language == "elixir" ? without_root(spec) : spec;
    for (const Row row : snap.exact(name)) {
        const Row up = t.parent[row];
        if (t.name(row) == name && speech(t.language(row)) == speech(language) &&
            // Most methods are of a type that it does not say: their files are not looked at.
            (up == analysis::index::SymbolTable::kNoRow ||
             spec.find(t.name(up)) != std::string_view::npos) &&
            analysis::resolve::declares_import(
                snap.files()[snap.row_file(row)]->extracted->surface(), snap.row_def(row), spec)) {
            out.push_back(row);
        }
    }
    return out;
}

WrittenWay written_way(const analysis::extract::FileFacts& facts, std::uint32_t ref, bool apart) {
    const auto receiver = facts.str(facts.refs.receiver[ref]);
    if (elixir_key(facts, ref)) {
        const auto module = struct_written(facts, ref);
        return {module.empty() ? receiver : module, std::string("key"),
                module.empty() && receiver == "?" ? ref + 1 : 0};
    }
    // What a model calls an association (`author`) is no type.
    const bool typed =
        apart && facts.refs.context[ref] != analysis::extract::RefContext::association;
    // `find('a').run()` and `find(1).run()` are one way: where they mean two things the index says
    // so of each (proven_ref).
    auto type = typed ? analysis::extract::unpassed(facts.str(facts.refs.receiver_type[ref]))
                      : std::string{};
    const auto itself = apart && type.empty() && receiver == "?" ? ref + 1 : 0;
    return {receiver, std::move(type), itself};
}

bool crowded_name(const IndexSnapshot& snap, std::string_view name) {
    return snap.exact(name).size() > analysis::resolve::kCandidateCap;
}

bool in_unnamed_object(const analysis::index::SymbolTable& t, Row row) {
    if (row == analysis::index::SymbolTable::kNoRow || t.kind[row] != NodeKind::method) {
        return false;
    }
    const Row parent = t.parent[row];
    if (parent != analysis::index::SymbolTable::kNoRow) { // of the function or the value around it
        return analysis::graph::callable(t.kind[parent]) || t.kind[parent] == NodeKind::constant ||
               t.kind[parent] == NodeKind::variable || t.kind[parent] == NodeKind::field;
    }
    return speech(t.language(row)) == speech("typescript") &&
           owner_part(t.qualified_name(row)).empty();
}

bool of_any_type(const IndexSnapshot& snap, std::uint32_t node) {
    return in_unnamed_object(snap.symbols(), snap.graph().ref(node).row) &&
           std::ranges::none_of(snap.graph().out(node), [](const QueryEdge& e) {
               return e.kind == analysis::graph::EdgeKind::overrides && certain(e);
           });
}

namespace {

/// Languages in which what a function defines is seen outside it: the statement defines it for all
/// once it has run, or a macro gives it to whoever calls that.
bool seen_outside(std::string_view language) {
    constexpr std::array<std::string_view, 7> names{"bash", "clojure", "cmake", "elixir",
                                                    "perl", "php",     "ruby"};
    return std::ranges::find(names, language) != names.end();
}

/// A sheet's own words, `$gap` and `@mixin card`, are none: SCSS alone reads them.
PageName page_name_of(const analysis::index::SymbolTable& t, Row row) {
    const auto kind = t.kind[row];
    const bool sheet = speech(t.language(row)) == speech("css");
    const bool page = analysis::extract::is_page(t.language(row));
    if (kind == NodeKind::section && (page || t.language(row) == "elixir")) { // in a `~H`
        return PageName::element;
    }
    if (!sheet && !page) {
        return PageName::none;
    }
    if (kind == NodeKind::variable && t.name(row).starts_with("--")) {
        return PageName::other; // `--gap: 1px`, a name no script can have
    }
    // Where a selector defines something, its name is all of the definition: a class of a
    // page's `<style>`, not one of its script.
    if (!sheet && t.end_byte[row] - t.start_byte[row] != t.name(row).size()) {
        return PageName::none;
    }
    if (kind == NodeKind::class_) {
        return PageName::class_;
    }
    return kind == NodeKind::constant ? PageName::other : PageName::none;
}

} // namespace

std::string owner_of(const analysis::index::SymbolTable& t, Row row) {
    if (const Row parent = t.parent[row]; parent != analysis::index::SymbolTable::kNoRow) {
        // The field of a Rust variant is of that one, and no value of the enum has it.
        const Row its_enum =
            t.language(row) == "rust" ? analysis::index::SymbolTable::kNoRow : enum_around(t, row);
        const Row type = its_enum == analysis::index::SymbolTable::kNoRow ? parent : its_enum;
        return names_type(t.kind[type]) ? std::string(t.name(type)) : std::string{};
    }
    return t.kind[row] == NodeKind::method ? std::string(owner_part(t.qualified_name(row)))
                                           : std::string{};
}

namespace {

/// The names of the types `type` and of what they are built on, up to `until`, and whether those
/// are all. Of a name that hundreds have each is asked: the bound is for what is above them.
std::pair<std::vector<std::string_view>, bool>
walk_up(const IndexSnapshot& snap, std::string_view type, std::string_view until) {
    constexpr std::size_t most_bases = 256;
    const auto& t = snap.symbols();
    const auto& g = snap.graph();
    std::deque<std::uint32_t> queue;
    for (const Row row : snap.exact(type)) {
        if (t.name(row) == type && names_type(t.kind[row])) {
            queue.push_back(snap.row_node(row));
        }
    }
    const auto most = queue.size() + most_bases;
    std::set<std::uint32_t> seen;
    std::vector<std::string_view> out;
    while (!queue.empty() && out.size() < most) {
        const auto node = queue.front();
        queue.pop_front();
        if (!seen.insert(node).second) {
            continue;
        }
        const auto row = g.ref(node).row;
        out.push_back(row == kNoIndex ? std::string_view{} : t.name(row));
        if (!until.empty() && out.back() == until) {
            break;
        }
        std::ranges::copy(snap.base_names().of(snap, node), std::back_inserter(queue));
    }
    return {std::move(out), queue.empty()};
}

} // namespace

std::vector<std::string_view> built_on(const IndexSnapshot& snap, std::string_view type) {
    return walk_up(snap, type, {}).first;
}

bool is_built_on(const IndexSnapshot& snap, std::string_view type, std::string_view base) {
    if (type == base) {
        return true;
    }
    const auto [names, all] = walk_up(snap, type, base);
    return !all || std::ranges::find(names, base) != names.end();
}

bool related_types(const IndexSnapshot& snap, std::string_view a, std::string_view b) {
    return is_built_on(snap, a, b) || is_built_on(snap, b, a);
}

namespace {

/// Whether method `row` is proven to override `base`, or one that does.
bool overrides(const IndexSnapshot& snap, Row row, Row base) {
    const auto& g = snap.graph();
    std::set<std::uint32_t> seen;
    std::vector<std::uint32_t> above{snap.row_node(row)};
    for (std::size_t i = 0; i < above.size(); ++i) {
        for (const QueryEdge& e : g.entity_out(above[i], EdgeKind::overrides)) {
            if (certain(e) && seen.insert(g.canonical(e.node)).second) {
                above.push_back(e.node);
            }
        }
    }
    return seen.contains(g.canonical(snap.row_node(base)));
}

} // namespace

bool told_by_labels(const IndexSnapshot& snap, Row a, Row b) {
    const auto& t = snap.symbols();
    const auto method = [&](Row row) {
        return t.language(row) == "swift" && analysis::graph::callable(t.kind[row]);
    };
    const auto takes = [&](Row row) {
        return snap.files()[snap.row_file(row)]->extracted->surface().parameters_of(
            snap.row_def(row));
    };
    if (!method(a) || !method(b) || t.name(a) != t.name(b) || takes(a) == takes(b)) {
        return false; // of a method that overrides another, too
    }
    const auto one = owner_of(t, a);
    const auto other = owner_of(t, b);
    return !one.empty() && !other.empty() && related_types(snap, one, other) &&
           !overrides(snap, a, b) && !overrides(snap, b, a); // `set(_: Int)` that of a `Base<T>`
}

Row type_of_member(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const Row up = t.parent[row];
    return up != analysis::index::SymbolTable::kNoRow && names_type(t.kind[up])
               ? up
               : member_of(snap, row);
}

std::optional<bool> setter_of(const IndexSnapshot& snap, Row getter, Row setter) {
    const auto& t = snap.symbols();
    const auto called = t.qualified_name(setter);
    if (!called.ends_with('=') || t.language(setter) != "ruby" || t.language(getter) != "ruby" ||
        called.substr(0, called.size() - 1) != t.qualified_name(getter)) {
        return std::nullopt;
    }
    const auto defs = [&](Row row) -> const analysis::extract::Defs& {
        return snap.files()[snap.row_file(row)]->extracted->surface().defs;
    };
    const auto of_class = [&](Row row) {
        return (defs(row).modifiers[snap.row_def(row)] & analysis::extract::modifier::static_) != 0;
    };
    if (of_class(getter) != of_class(setter)) {
        return std::nullopt;
    }
    const auto begin = [&](Row row) { return defs(row).name_range[snap.row_def(row)].bytes.begin; };
    return snap.row_file(getter) == snap.row_file(setter) && begin(getter) == begin(setter);
}

NamesakeLists::List NamesakeLists::of(const IndexSnapshot& snap, std::string_view name,
                                      std::string_view group) {
    const std::scoped_lock lock(mutex_);
    List& list = lists_[{std::string(name), std::string(group)}];
    if (!list) {
        const auto& t = snap.symbols();
        const auto rows = snap.exact(name);
        auto found = std::make_shared<Namesakes>();
        found->crowded = rows.size() > analysis::resolve::kCandidateCap;
        for (const Row row : rows) {
            if (t.name(row) == name && speech(t.language(row)) == group) {
                found->all.emplace_back(row, owner_of(t, row));
            }
        }
        std::ranges::sort(found->all, {}, &Namesake::first);
        for (const auto& [row, type] : found->all) {
            found->by_qualified[t.qname_sid[row]].push_back(row);
            found->by_type[type].push_back(row);
        }
        list = std::move(found);
    }
    return list;
}

NameSubject::NameSubject(const IndexSnapshot& snap, std::uint32_t node, NamesakeLists& lists,
                         SymbolParts& all_parts) {
    const auto& t = snap.symbols();
    const auto row = snap.graph().ref(node).row;
    name = std::string(t.name(row));
    qualified = std::string(t.qualified_name(row));
    language = std::string(t.language(row));
    const auto called = lists.of(snap, name, speech(language));
    crowded = called->crowded;
    nodes = snap.graph().entity(node);
    for (const auto n : nodes) {
        files.push_back(snap.graph().ref(n).file);
        rows_.push_back(snap.graph().ref(n).row);
    }
    std::ranges::sort(rows_);
    owner = owner_of(t, row);
    const auto kind = t.kind[row];
    member = kind == NodeKind::method || kind == NodeKind::field;
    nested = !member && !owner.empty();
    // Ruby reads a constant where the code stands before it asks the class; a type is always read
    // so.
    inherited = member || (nested && (language == "python" || language == "php" ||
                                      (language == "ruby" && !names_type(kind))));
    type = names_type(kind);
    embedded = type && language == "go" && is_embedded(snap, nodes);
    if (member && language == "ruby" && name.size() > 1 && name.ends_with('=') &&
        analysis::extract::name_byte(name[name.size() - 2])) {
        attribute = name.substr(0, name.size() - 1);
    }
    page_name = page_name_of(t, row);
    abroad = std::ranges::any_of(rows_, [&](Row each) { return named_abroad(snap, each); });
    if (!member && owner.empty() && owner_part(t.qualified_name(row)) != std::string_view{} &&
        t.parent[row] == analysis::index::SymbolTable::kNoRow) {
        nested = true; // Lua `function M.run()`, JavaScript `exports.run = ...`
        owner = std::string(owner_part(t.qualified_name(row)));
    }
    if ((t.flags[row] & analysis::index::symbol_flags::quoted) != 0) {
        quoted = row;
    }
    const auto& facts = snap.files()[snap.row_file(row)]->extracted->surface();
    const bool given = !analysis::extract::given_to(facts, snap.row_def(row)).empty();
    nested = nested || given; // and who has the object calls it, wherever it was given
    const auto visibility = facts.defs.visibility[snap.row_def(row)];
    const bool lua = speech(language) == speech("lua");
    if (const Row parent = t.parent[row];
        parent != analysis::index::SymbolTable::kNoRow && !given &&
        (kind == NodeKind::function || kind == NodeKind::macro || names_type(kind))) {
        const bool in_code = analysis::graph::callable(t.kind[parent]);
        given_out = language == "elixir" && (in_code || t.kind[parent] == NodeKind::macro) &&
                    !names_type(kind);
        // `List(u8).Item` of Zig is of the type that the function returns.
        nested = nested || (language == "zig" && in_code);
        const bool stays = !seen_outside(language) && language != "zig" &&
                           (!lua || visibility == analysis::extract::Visibility::private_);
        if (in_code && stays && kind != NodeKind::macro) {
            enclosing = parent;
        }
    }
    if ((kind == NodeKind::function || names_type(kind)) && !given &&
        !facts.block_of(snap.row_def(row)).empty()) {
        blocked = row;
    }
    const bool top = t.parent[row] == analysis::index::SymbolTable::kNoRow;
    file_only = visibility == analysis::extract::Visibility::file || // Kotlin's `private val x`:
                (visibility == analysis::extract::Visibility::private_ && top &&
                 enforces_private(language));
    titled = std::ranges::binary_search(analysis::extract::titled_tests(facts), snap.row_def(row));
    for (std::uint32_t i = 0; i < facts.tests.size(); ++i) {
        provider = provider || (facts.tests.def[i] == snap.row_def(row) &&
                                analysis::extract::provides(facts.tests.kind[i]) &&
                                facts.str(facts.tests.name[i]) == name);
    }
    if (language == "ruby" && quoted != row &&
        analysis::extract::free_method(facts, snap.row_def(row))) {
        const analysis::extract::BlockScopes blocks(facts);
        const auto at = facts.defs.name_range[snap.row_def(row)].bytes.begin;
        grouped = blocks.confines(blocks.at(at)) ? row : grouped;
    }
    lexical =
        language == "lua" && (file_only || visibility == analysis::extract::Visibility::private_);
    if (visibility == analysis::extract::Visibility::private_ && enforces_private(language)) {
        for (Row up = t.parent[row]; up != analysis::index::SymbolTable::kNoRow;
             up = t.parent[up]) {
            confined = names_type(t.kind[up]) ? std::string(t.name(up)) : confined;
        }
    }
    family_ = all_parts.of(row, called);
}

const Namesake* NameSubject::namesake(Row row) const {
    const auto found = std::ranges::lower_bound(*family_.others, row, {}, &Namesake::first);
    return found == family_.others->end() || found->first != row || own(row) ? nullptr : &*found;
}

bool NameSubject::namesake_in(std::string_view name_of_type) const {
    const auto declared = family_.called->by_type.find(name_of_type);
    return declared != family_.called->by_type.end() &&
           std::ranges::any_of(declared->second, [&](Row row) { return namesake(row) != nullptr; });
}

std::vector<Row> NameSubject::namesakes_in(std::string_view name_of_type) const {
    std::vector<Row> out;
    if (const auto declared = family_.called->by_type.find(name_of_type);
        declared != family_.called->by_type.end()) {
        std::ranges::copy_if(declared->second, std::back_inserter(out),
                             [&](Row row) { return namesake(row) != nullptr; });
    }
    return out;
}

bool NameSubject::has_node(std::uint32_t node) const {
    return std::ranges::find(nodes, node) != nodes.end();
}

bool NameSubject::in_file(std::uint32_t file) const {
    return std::ranges::find(files, file) != files.end();
}

bool NameSubject::used_in(const IndexSnapshot& snap, std::uint32_t file) const {
    used_in_asked_.call([&] {
        for (const QueryEdge& e : snap.graph().entity_in(nodes.front())) {
            if (is_dependency(e.kind) && certain(e)) {
                used_in_.push_back(snap.graph().ref(e.node).file);
            }
        }
        std::ranges::sort(used_in_);
        const auto again = std::ranges::unique(used_in_);
        used_in_.erase(again.begin(), again.end());
    });
    return std::ranges::binary_search(used_in_, file);
}

std::span<const Row> NameSubject::of_whole_name(const IndexSnapshot& snap) const {
    const auto row = snap.graph().ref(nodes.front()).row;
    const auto alike = family_.called->by_qualified.find(snap.symbols().qname_sid[row]);
    return alike == family_.called->by_qualified.end() ? std::span<const Row>{} : alike->second;
}

std::optional<bool> NameSubject::part(Row row) const {
    const auto found = std::ranges::lower_bound(parts(), row, {}, &SymbolPart::row);
    return found == parts().end() || found->row != row ? std::nullopt
                                                       : std::optional(found->proven);
}

} // namespace ulsp::indexer
