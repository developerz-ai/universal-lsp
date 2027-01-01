#include "index/elixir_files.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "index/elixir_aliases.hpp"
#include "index/file_text.hpp"
#include "index/name_subject.hpp"
#include "index/parse_budget.hpp"

#include <algorithm>
#include <memory_resource>
#include <optional>
#include <span>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

bool elixir_module(const SymbolTable& t, Row row) {
    return (t.kind[row] == NodeKind::module || t.kind[row] == NodeKind::interface) &&
           t.language(row) == "elixir";
}

/// Whether module `def` may run a macro that is not the language's: what makes a module in it that
/// no `defmodule` of its text says. A module around it may have it at hand.
static bool runs_macros(const FileFacts& facts, std::uint32_t def) {
    const auto whole = facts.defs.range[def].bytes;
    const auto is_around = [&](std::uint32_t scope) {
        auto around = facts.defs.parent[def];
        while (around != scope && around != kNone) {
            around = facts.defs.parent[around];
        }
        return around == scope;
    };
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const auto at = facts.imports.range[i].bytes.begin; // of a `use`, `import` or `require`
        if (facts.imports.bound_count[i] == 0 && at < whole.end &&
            (at >= whole.begin || is_around(analysis::extract::definition_at(facts, at)))) {
            return true;
        }
    }
    return false;
}

RenamedModule::RenamedModule(const IndexSnapshot& snap, std::uint32_t node,
                             std::string_view new_name)
    : name(snap.symbols().name(snap.graph().ref(node).row)), renamed(new_name),
      whole(snap.symbols().qualified_name(snap.graph().ref(node).row)),
      now(whole.substr(0, whole.size() - std::min(name.size(), whole.size())) + renamed) {
    const auto& t = snap.symbols();
    for (const auto twin : snap.graph().entity(node)) {
        const Row own = snap.graph().ref(twin).row;
        makes_more =
            makes_more ||
            runs_macros(snap.files()[snap.row_file(own)]->extracted->surface(), snap.row_def(own));
        for (const Row each : snap.rows_of_file(snap.row_file(own))) {
            auto around = t.parent[each];
            while (around != SymbolTable::kNoRow && around != own) {
                around = t.parent[around];
            }
            if (around == own && elixir_module(t, each)) {
                inside.emplace(t.qualified_name(each));
            }
        }
    }
    for (Row row = 0; row < t.size(); ++row) {
        if (elixir_module(t, row) && within_module(t.qualified_name(row), whole) &&
            t.qualified_name(row) != whole && !inside.contains(t.qualified_name(row))) {
            apart.emplace(t.qualified_name(row));
        }
    }
}

bool RenamedModule::takes_along(std::string_view module) const {
    for (auto end = module.size(); end != std::string_view::npos && end > whole.size();
         end = module.rfind('.', end - 1)) {
        if (inside.contains(module.substr(0, end))) {
            return true;
        }
        if (apart.contains(module.substr(0, end))) {
            return false;
        }
    }
    return module == whole;
}

bool RenamedModule::is_untold(std::string_view module) const {
    if (!makes_more) {
        return false;
    }
    for (auto end = module.size(); end != std::string_view::npos && end > whole.size();
         end = module.rfind('.', end - 1)) {
        if (inside.contains(module.substr(0, end)) || apart.contains(module.substr(0, end))) {
            return false;
        }
    }
    return module != whole && within_module(module, whole);
}

bool ElixirFiles::holds_code(const FileRecord& record) {
    return !record.is_config() && (record.language() == "elixir" || record.language() == "heex");
}

ModulePlaces ElixirFiles::places(const FileRecord& record, std::string_view text) const {
    analysis::parse::TimeLimit limit(kNamesTime);
    auto read = module_places(language(record), snap_.languages(), text, scan_.stop);
    if (!read) {
        unread(record);
    }
    return std::move(*read);
}

std::shared_ptr<const FileFacts> ElixirFiles::facts(const FileRecord& record,
                                                    std::string_view text) const {
    if (core::hash128(text) == record.content) {
        return record.extracted->full();
    }
    analysis::parse::TimeLimit limit(kNamesTime);
    auto extracted =
        analysis::extract::extract_file_facts(language(record), text,
                                              {.registry = &snap_.languages(),
                                               .stop = scan_.stop,
                                               .scratch = std::pmr::get_default_resource(),
                                               .skip = {}});
    if (!extracted) {
        unread(record);
    }
    return std::make_shared<const FileFacts>(std::move(extracted.value()));
}

namespace {

/// Adds what the statements of `file` bind that `wanted` is true of. `quoted`: whether what is
/// in_a_body() at a byte of it is in a `quote`.
template <class Wanted, class Quoted>
void add_handed(std::uint32_t file, const FileFacts& facts, const ElixirAliases& aliases,
                Wanted&& wanted, Quoted&& quoted, std::set<HandedAlias>& out) {
    for (const auto& each : aliases.all()) {
        if (each.statement == kNone || !wanted(each)) {
            continue;
        }
        const bool macro = in_a_body(facts, each.statement) && quoted(each.statement);
        out.insert({std::string(each.name), each.whole, each.given, macro ? file : kNone});
    }
}

} // namespace

std::vector<HandedAlias> handed_aliases(const IndexSnapshot& snap) {
    std::set<HandedAlias> out;
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (!ElixirFiles::holds_code(record)) {
            continue;
        }
        const auto& facts = record.extracted->surface();
        const bool quotes = analysis::extract::may_have(record.extracted->beside().words, "quote");
        add_handed(
            file, facts, ElixirAliases(facts, {}), [](const auto&) { return true; },
            [&](std::uint32_t) { return quotes; }, out);
    }
    return {out.begin(), out.end()};
}

std::vector<HandedAlias> ElixirFiles::handed() const {
    std::set<HandedAlias> out;
    for (std::uint32_t file = 0; file < snap_.files().size(); ++file) {
        const auto& record = *snap_.files()[file];
        if (!holds_code(record)) {
            continue;
        }
        const FileText text(scan_, record.path);
        if (!binds_a_part(record.extracted->surface()) &&
            core::hash128(text.view()) == record.content) {
            continue; // else it was saved since, and may have an `alias` that no index knows of
        }
        const auto now = facts(record, text.view());
        std::optional<ModulePlaces> read; // for its quotes, once a statement may be in one
        add_handed(
            file, *now, ElixirAliases(*now, text.view()),
            [&](const auto& each) {
                return within_module(subject_.whole, each.whole) ||
                       each.name == first_part(subject_.whole); // which then may mean another
            },
            [&](std::uint32_t at) {
                if (!read) {
                    read = places(record, text.view());
                }
                return read->quoted(at);
            },
            out);
    }
    return {out.begin(), out.end()};
}

void ElixirFiles::unread(const FileRecord& record) const {
    throw core::BudgetExceeded("indexer::ElixirFiles",
                               "'" + record.path +
                                   "' could not be read in time to tell how it names '" +
                                   subject_.whole + "'",
                               "nothing was written; ask again");
}

const analysis::parse::Language& ElixirFiles::language(const FileRecord& record) const {
    const auto* found = snap_.languages().find(record.language());
    if (found == nullptr) {
        unread(record);
    }
    return *found;
}

bool ElixirFiles::binds_a_part(const FileFacts& facts) const {
    const auto dotted = "." + subject_.whole + ".";
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto bound =
            std::span(imports.bound_names).subspan(imports.first_bound[i], imports.bound_count[i]);
        const auto last = last_part(facts.str(imports.spec[i]));
        if (!bound.empty() && (dotted.find("." + std::string(last) + ".") != std::string::npos ||
                               std::ranges::any_of(bound, [&](auto name) {
                                   return facts.str(name) == first_part(subject_.whole);
                               }))) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::indexer
