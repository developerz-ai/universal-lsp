#include "index/shapes.hpp"

#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/base_names.hpp"
#include "index/name_subject.hpp"
#include "index/named_files.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::Visibility;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

bool is_member(NodeKind kind) {
    return kind == NodeKind::method || kind == NodeKind::field;
}

/// Whether the language goes by what a type has, for some of its types at least.
bool by_shape(std::string_view language) {
    return is_script(language) || language == "python";
}

bool used(const IndexSnapshot& snap, std::uint32_t node) {
    return std::ranges::any_of(snap.graph().entity_in(node),
                               [](const QueryEdge& e) { return is_dependency(e.kind); });
}

/// Whether type `row`, of a language that is one of those, takes what has its members.
bool takes_a_shape(const IndexSnapshot& snap, Row row) {
    return is_script(snap.symbols().language(row)) ||
           snap.base_names().names(snap, snap.row_node(row), "Protocol");
}

/// `code` without the blanks and comments that it begins with.
std::string_view first_code(std::string_view code) {
    for (;;) {
        code = code.substr(std::min(code.find_first_not_of(" \t\r\n"), code.size()));
        const auto end = code.starts_with("//")   ? code.find('\n')
                         : code.starts_with("/*") ? code.find("*/", 2)
                                                  : 0;
        if (end == 0) {
            return code;
        }
        code = code.substr(std::min(end, code.size()));
        code.remove_prefix(code.starts_with("*/") ? 2 : 0);
    }
}

} // namespace

const Shapes::Type& Shapes::type(std::uint32_t node) {
    constexpr std::size_t most_types = 64; // it and its bases
    const auto [it, fresh] = types_.try_emplace(node);
    Type& out = it->second;
    if (!fresh) {
        return out;
    }
    const auto& g = snap_.graph();
    const auto& t = snap_.symbols();
    std::vector<std::uint32_t> chain{node};
    std::set<std::uint32_t> known{node};
    for (std::size_t i = 0; i < chain.size() && i < most_types; ++i) {
        for (const QueryEdge& e : g.entity_out(chain[i], EdgeKind::contains)) {
            const Row row = g.ref(e.node).row;
            if (row == kNoIndex || !is_member(t.kind[row])) {
                continue;
            }
            const auto& defs = snap_.files()[snap_.row_file(row)]->extracted->surface().defs;
            const auto def = snap_.row_def(row);
            const auto name = t.name(row);
            if ((defs.modifiers[def] & analysis::extract::modifier::static_) != 0 ||
                name == "constructor" || name == "__init__") {
                continue; // no object has it, or each its own
            }
            out.closed =
                out.closed || name.starts_with('#') ||
                (is_script(t.language(row)) && (defs.visibility[def] == Visibility::private_ ||
                                                defs.visibility[def] == Visibility::protected_));
            out.members.try_emplace(name, row);
        }
        out.open_ended = out.open_ended || snap_.base_names().open_ended(snap_, chain[i]);
        for (const auto base : snap_.base_names().of(snap_, chain[i])) {
            if (known.insert(base).second) {
                chain.push_back(base);
            }
        }
    }
    return out;
}

bool Shapes::optional(Row member) {
    const auto& t = snap_.symbols();
    if (const auto known = optional_.find(member); known != optional_.end()) {
        return known->second;
    }
    if (!is_script(t.language(member))) {
        return false;
    }
    const auto file = snap_.row_file(member);
    if (!held_ || held_file_ != file) {
        if (time_.over()) {
            cut_ = true;
            return false;
        }
        held_.emplace(snap_, scan_, file);
        held_file_ = file;
    }
    // `shut?(): void`, which the index does not keep. A file that has changed says nothing of it.
    const auto def = held_->def_of(member);
    const auto name = held_->surface() == nullptr || def == analysis::extract::kNone
                          ? analysis::extract::Span{}
                          : held_->surface()->defs.name_range[def].bytes;
    const auto text = held_->text();
    const bool may_be_missing = name.end <= text.size() &&
                                text.substr(name.begin, name.end - name.begin) == t.name(member) &&
                                first_code(text.substr(name.end)).starts_with('?');
    optional_.emplace(member, may_be_missing);
    return may_be_missing;
}

bool Shapes::has_all(const Type& own, const Type& asked) {
    return std::ranges::all_of(asked.members, [&](const auto& member) {
        return own.members.contains(member.first) || optional(member.second);
    });
}

std::vector<Row> Shapes::used_members(std::string_view name, bool script) {
    const auto& t = snap_.symbols();
    std::vector<Row> out;
    for (const Row row : snap_.exact(name)) {
        if (t.name(row) == name && is_member(t.kind[row]) && by_shape(t.language(row)) &&
            is_script(t.language(row)) == script && t.parent[row] != SymbolTable::kNoRow &&
            analysis::graph::names_type(t.kind[t.parent[row]]) &&
            takes_a_shape(snap_, t.parent[row]) && used(snap_, snap_.row_node(row)) &&
            !type(snap_.row_node(t.parent[row])).closed) {
            out.push_back(row);
        }
    }
    return out;
}

const Shapes::Asked* Shapes::asked(std::string_view name, bool script) {
    if (const auto known = asked_.find({name, script}); known != asked_.end()) {
        return &known->second;
    }
    const auto rows = used_members(name, script);
    const auto type_of = [&](Row row) -> const Type& {
        return type(snap_.row_node(snap_.symbols().parent[row]));
    };
    std::map<std::string_view, std::size_t> had; // by how many of them
    for (const Row row : rows) {
        for (const auto& [member, at] : type_of(row).members) {
            ++had[member];
        }
    }
    Asked out;
    for (const Row row : rows) {
        const std::pair<const std::string_view, Row>* rarest = nullptr;
        for (const auto& member : type_of(row).members) {
            if ((rarest == nullptr || had[member.first] < had[rarest->first]) &&
                !optional(member.second)) {
                rarest = &member;
            }
        }
        (rarest == nullptr ? out.of_any : out.by_rarest[rarest->first]).push_back(row);
    }
    return cut_ ? nullptr : &asked_.emplace(std::pair(name, script), std::move(out)).first->second;
}

std::optional<std::vector<std::uint32_t>> Shapes::fits(std::uint32_t node) {
    const auto& t = snap_.symbols();
    auto out = stood_for(node);
    if (!out || out->empty()) {
        return out;
    }
    const Type& has = type(snap_.row_node(t.parent[snap_.graph().ref(node).row]));
    std::erase_if(*out, [&](std::uint32_t other) {
        const Row wanted = t.parent[snap_.graph().ref(other).row];
        if (t.kind[wanted] == NodeKind::class_ && is_script(t.language(wanted))) {
            return true;
        }
        const Type& asked = type(snap_.row_node(wanted));
        // A table of options is fitted by whatever there is. Hooks, `run?(): void`, are by who has
        // the one that is asked about: called by its new name it would not run, without a word.
        const bool options = t.kind[snap_.graph().ref(other).row] == NodeKind::field &&
                             std::ranges::all_of(asked.members, [&](const auto& member) {
                                 return optional(member.second);
                             });
        return options || !has_all(has, asked);
    });
    return cut_ ? std::nullopt : std::move(out);
}

std::optional<std::vector<std::uint32_t>> Shapes::stood_for(std::uint32_t node) {
    const auto& t = snap_.symbols();
    const Row row = snap_.graph().ref(node).row;
    std::vector<std::uint32_t> out;
    if (row == kNoIndex || !is_member(t.kind[row]) || !by_shape(t.language(row)) ||
        t.parent[row] == SymbolTable::kNoRow || t.kind[t.parent[row]] != NodeKind::class_) {
        return out;
    }
    const Row own = t.parent[row];
    cut_ = false;
    const Asked* asked = this->asked(t.name(row), is_script(t.language(row)));
    if (asked == nullptr) {
        return std::nullopt;
    }
    if (asked->of_any.empty() && asked->by_rarest.empty()) {
        return out; // before its members and those of its bases are read
    }
    const Type& has = type(snap_.row_node(own));
    const auto add = [&](const std::vector<Row>& members) {
        for (const Row other : members) {
            const Row wanted = t.parent[other];
            // An interface called as the class beside it is more of that.
            const bool itself =
                wanted == own || (t.qualified_name(wanted) == t.qualified_name(own) &&
                                  snap_.row_file(wanted) == snap_.row_file(own));
            if (!itself && (has.open_ended || has_all(has, type(snap_.row_node(wanted))))) {
                out.push_back(snap_.row_node(other));
            }
        }
    };
    add(asked->of_any);
    if (has.open_ended) { // and may have any other
        for (const auto& [member, rows] : asked->by_rarest) {
            add(rows);
        }
    } else {
        for (const auto& [member, at] : has.members) {
            if (const auto rows = asked->by_rarest.find(member); rows != asked->by_rarest.end()) {
                add(rows->second);
            }
        }
    }
    std::ranges::sort(out, {}, [&](std::uint32_t each) { return snap_.graph().ref(each).row; });
    return cut_ ? std::nullopt : std::optional(std::move(out));
}

} // namespace ulsp::indexer
