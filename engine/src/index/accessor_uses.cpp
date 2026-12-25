// A symbol used from another language of its family by the name that has there: Kotlin's
// property `size` as Java's `cart.getSize()`, Java's `getName()` as Kotlin's `user.name`
// (analysis/resolve/accessors.hpp). The word is another one, so no search for the symbol's
// name finds it, and a rename has to say so: the name there follows this one.
#include "index/accessor_uses.hpp"

#include "analysis/resolve/accessors.hpp"
#include "analysis/resolve/types.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/file_text.hpp"
#include "index/known_words.hpp"

#include <algorithm>
#include <map>
#include <string_view>
#include <tuple>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

/// `name`, in a file of `language`, is an accessor of `target`, or the property it reads.
bool accessor_name(const IndexSnapshot& snap, std::string_view language, std::string_view name,
                   Row target) {
    const auto& t = snap.symbols();
    const auto own = t.name(target);
    const auto kind = t.kind[target];
    const bool property =
        kind == NodeKind::field || kind == NodeKind::variable || kind == NodeKind::constant;
    if (name == own || language == t.language(target) ||
        !(property || analysis::graph::callable(kind)) ||
        !(property ? analysis::resolve::accessor_of(name, own)
                   : analysis::resolve::accessor_of(own, name))) {
        return false;
    }
    const auto* here = snap.languages().find(language);
    const auto* there = snap.languages().find(t.language(target));
    return here != nullptr && there != nullptr && here->family() == there->family() &&
           here->rules().receivers.elsewhere.accessors != property &&
           there->rules().receivers.elsewhere.accessors == property;
}

/// The names of `row` that `file`, of another language of its family, may use it by and have
/// no edge for it.
std::vector<std::string> names_elsewhere(const IndexSnapshot& snap, Row row) {
    auto out = given_names(snap, row);
    const auto& t = snap.symbols();
    const auto own = t.name(row);
    const auto* language = snap.languages().find(t.language(row));
    if (language == nullptr) {
        return out;
    }
    std::vector<std::string> spelled;
    if (language->rules().receivers.elsewhere.accessors) {
        spelled = analysis::resolve::getters_of(own);
        std::ranges::move(analysis::resolve::setters_of(own), std::back_inserter(spelled));
    } else if (analysis::graph::callable(t.kind[row])) {
        spelled = analysis::resolve::properties_of(own);
    }
    const auto namesakes = snap.exact(own).size();
    std::ranges::copy_if(spelled, std::back_inserter(out), [&](const std::string& name) {
        return name != own &&
               namesakes + snap.exact(name).size() > analysis::resolve::kCandidateCap;
    });
    return out;
}

/// Whether an edge out of the definition around reference `ref`, or out of the file, says what
/// it means: this symbol, another of the name, or one it is an accessor of.
bool explained(const IndexSnapshot& snap, const analysis::extract::FileFacts& facts,
               std::uint32_t scope, std::uint32_t ref) {
    const auto name = facts.str(facts.refs.name[ref]);
    return std::ranges::any_of(snap.graph().out(scope), [&](const QueryEdge& e) {
        const auto to = snap.graph().ref(e.node).row;
        return to != kNoIndex && is_dependency(e.kind) &&
               ((certain(e) && snap.symbols().name(to) == name) ||
                by_accessor(snap, facts, ref, to));
    });
}

/// The line that `at` is on, for a reader.
std::string line_at(std::string_view text, std::uint32_t at) {
    constexpr std::size_t longest = 160;
    const auto line_begin = text.rfind('\n', at == 0 ? 0 : at - 1);
    const auto from =
        text.find_first_not_of(" \t", line_begin == std::string_view::npos ? 0 : line_begin + 1);
    const auto line = text.substr(from, text.find('\n', at) - from);
    return core::one_line(std::string(core::utf8::head(line, longest)));
}

} // namespace

std::vector<std::string> given_names(const IndexSnapshot& snap, Row row) {
    std::vector<std::string> out;
    const auto* language = snap.languages().find(snap.symbols().language(row));
    if (language == nullptr || !language->rules().receivers.elsewhere.file_class) {
        return out;
    }
    const auto& facts = snap.files()[snap.row_file(row)]->extracted->surface();
    const auto at = facts.defs.name_range[snap.row_def(row)].bytes.begin;
    const auto& given = *facts.namespace_aliases;
    for (std::size_t i = 0; i < given.size(); ++i) {
        if (given.target[i].length != 0 && given.statement[i].begin == at) {
            out.emplace_back(facts.str(given.name[i]));
        }
    }
    return out;
}

void uses_elsewhere(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan,
                    NameUses& out) {
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex) {
        return;
    }
    const auto names = names_elsewhere(snap, row);
    const auto given = given_names(snap, row);
    if (names.empty()) {
        return; // of nearly every symbol
    }
    const auto& languages = snap.languages();
    const auto language = snap.symbols().language(row);
    const auto family = languages.family(language);
    KnownWords known(snap, scan, {names.begin(), names.end()});
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (record.is_config() || record.language() == language ||
            languages.family(record.language()) != family ||
            (scan.only && !std::ranges::binary_search(*scan.only, file)) ||
            !known.may_have_one(file)) {
            continue;
        }
        if (scan.expired && scan.expired()) {
            out.complete = false;
            ++out.unread;
            continue;
        }
        const auto& facts = record.extracted->facts();
        std::map<std::uint32_t, std::uint32_t> nodes{
            {analysis::extract::kNone, snap.file_node(file)}}; // by definition
        for (const auto each : snap.rows_of_file(file)) {
            nodes.emplace(snap.row_def(each), snap.row_node(each));
        }
        std::optional<FileText> text;
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            const auto name = facts.str(facts.refs.name[i]);
            const auto scope = nodes.find(facts.refs.enclosing[i]);
            if (std::ranges::find(names, name) == names.end() ||
                facts.refs.keyword_owner(i) != nullptr || scope == nodes.end() ||
                explained(snap, facts, scope->second, i)) {
                continue;
            }
            if (!text) {
                text.emplace(scan, record.path);
            }
            const auto range = facts.refs.range[i];
            if (range.bytes.end > text->view().size()) {
                break; // another text by now, or none
            }
            if (out.elsewhere.size() == scan.limit) {
                out.more = true;
                return;
            }
            out.accessors = out.accessors || std::ranges::find(given, name) == given.end();
            const auto at = identifier_in(text->view(), range.bytes, name);
            out.elsewhere.push_back(
                {file, at.begin, at.end, range.start_line, line_at(text->view(), at.begin)});
        }
    }
}

bool by_accessor(const IndexSnapshot& snap, const analysis::extract::FileFacts& facts,
                 std::uint32_t ref, Row target) {
    return accessor_name(snap, facts.language, facts.str(facts.refs.name[ref]), target);
}

std::vector<ReferenceSite> accessor_sites(const IndexSnapshot& snap, std::uint32_t node) {
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex) {
        return {};
    }
    auto out = alias_sites(snap, node);
    std::erase_if(out, [&](const ReferenceSite& site) {
        return !accessor_name(snap, snap.files()[site.file]->language(), site.as, row);
    });
    // `getSize()` that overrides the property, and the one that this overrides.
    const auto add = [&](const std::vector<QueryEdge>& edges) {
        for (const QueryEdge& e : edges) {
            const Row other = snap.graph().ref(e.node).row;
            const auto name = snap.symbols().name(other);
            if (!accessor_name(snap, snap.symbols().language(other), name, row)) {
                continue;
            }
            const auto file = snap.row_file(other);
            const auto& at =
                snap.files()[file]->extracted->facts().defs.name_range[snap.row_def(other)];
            out.push_back({.file = file,
                           .begin = at.bytes.begin,
                           .end = at.bytes.end,
                           .certain = e.candidates == 0,
                           .source = e.node,
                           .line = at.start_line,
                           .as = std::string(name)});
        }
    };
    add(snap.graph().entity_in(node, EdgeKind::overrides));
    add(snap.graph().entity_out(node, EdgeKind::overrides));
    std::ranges::sort(out, {}, [](const ReferenceSite& s) { return std::tie(s.file, s.begin); });
    return out;
}

} // namespace ulsp::indexer
