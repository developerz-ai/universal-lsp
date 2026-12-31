#include "index/delegates.hpp"

#include "analysis/extract/file_facts.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/queries.hpp"
#include "index/asked_arity.hpp"
#include "index/elixir_aliases.hpp"
#include "index/file_text.hpp"
#include "index/name_subject.hpp"

#include <algorithm>

namespace ulsp::indexer {
namespace {

constexpr std::string_view keyword = "defdelegate";

/// What `key`, `to:`, has in `text`; "" where it is not there.
std::string_view option(std::string_view text, std::string_view key) {
    for (auto at = text.find(key); at != std::string_view::npos; at = text.find(key, at + 1)) {
        const auto begin = text.find_first_not_of(" \t\r\n", at + key.size());
        const auto line = text.substr(0, at).rfind('\n') + 1; // npos + 1 is 0
        if (text.substr(line, at - line).find('#') != std::string_view::npos) {
            continue; // a comment: `# to: Other`
        }
        if (std::string_view(" \t\r\n,[(").find(text[at - 1]) != std::string_view::npos &&
            begin != std::string_view::npos) {
            return text.substr(begin, text.find_first_of(" \t\r\n,])", begin) - begin);
        }
    }
    return {};
}

} // namespace

Delegated delegated(std::string_view definition) {
    return definition.starts_with(keyword)
               ? Delegated{option(definition, "to:"), option(definition, "as:")}
               : Delegated{};
}

std::optional<std::string> Delegates::to(Row row) const {
    const auto file = snap_.row_file(row);
    const auto& record = *snap_.files()[file];
    if (snap_.symbols().language(row) != "elixir") {
        return std::nullopt;
    }
    const auto& facts = record.extracted->surface();
    const auto& defs = facts.defs;
    const auto range = defs.range[snap_.row_def(row)].bytes;
    const auto name = defs.name_range[snap_.row_def(row)].bytes;
    if (name.begin - range.begin <= keyword.size()) {
        return std::nullopt; // `def open`: most are, and for those no file is read
    }
    const FileText held(scan_, record.path);
    if (!held.present() || core::hash128(held.view()) != record.content) {
        return std::nullopt;
    }
    const auto [module, as] = delegated(held.view().substr(range.begin, range.end - range.begin));
    return module.empty() || !as.empty()
               ? std::nullopt
               : std::optional(ElixirAliases(facts, held.view()).whole(module, name.begin));
}

std::vector<Delegates::Row> Delegates::taking(Row row, Row module) const {
    const auto& t = snap_.symbols();
    const auto takes = [&](Row each) {
        return analysis::extract::takes_of(
            snap_.files()[snap_.row_file(each)]->extracted->surface(), snap_.row_def(each));
    };
    const auto own = takes(row);
    auto rows = named_whole(snap_, t.name(row), t.language(row),
                            std::string(t.qualified_name(module)) + "." + std::string(t.name(row)));
    std::erase_if(rows, [&](Row each) {
        const auto its = takes(each);
        return each == row || !own || !its || own->most < its->least || its->most < own->most;
    });
    return rows;
}

std::vector<Delegates::Row> Delegates::targets(Row row) const {
    const auto& t = snap_.symbols();
    std::vector<Row> out;
    if (const auto module = to(row)) {
        const auto last = last_part(*module);
        for (const QueryEdge& e : snap_.graph().out(snap_.row_node(row))) {
            const Row named = snap_.graph().ref(e.node).row;
            if (certain(e) && named != kNoIndex && last_part(t.name(named)) == last) {
                const auto its = taking(row, named);
                out.insert(out.end(), its.begin(), its.end());
            }
        }
    }
    return out;
}

std::vector<QueryEdge> Delegates::of(std::uint32_t node) const {
    const auto& t = snap_.symbols();
    const Row row = snap_.graph().ref(node).row;
    std::vector<QueryEdge> out;
    if (row == kNoIndex || t.language(row) != "elixir") {
        return out;
    }
    const auto add = [&](Row each) {
        out.push_back({.node = snap_.row_node(each), .kind = analysis::graph::EdgeKind::overrides});
    };
    std::ranges::for_each(targets(row), add);
    if (const Row module = t.parent[row]; module != analysis::index::SymbolTable::kNoRow) {
        for (const QueryEdge& e : snap_.graph().in(snap_.row_node(module))) {
            const Row from = snap_.graph().ref(e.node).row;
            if (certain(e) && from != kNoIndex && t.name(from) == t.name(row)) {
                const auto its = targets(from);
                if (std::ranges::find(its, row) != its.end()) {
                    add(from);
                }
            }
        }
    }
    return out;
}

std::string Delegates::outside(std::uint32_t node) const {
    const Row row = snap_.graph().ref(node).row;
    const auto module = row == kNoIndex ? std::nullopt : to(row);
    return module && targets(row).empty() ? *module : std::string{};
}

} // namespace ulsp::indexer
