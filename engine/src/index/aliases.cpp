#include "index/aliases.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/type_hints.hpp"
#include "engine/index/queries.hpp"
#include "index/name_subject.hpp"
#include "index/name_verdict.hpp"
#include "index/named_files.hpp"

#include <algorithm>
#include <span>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::graph::EdgeKind;
using analysis::index::Row;

/// A barrel of a barrel: further than that nobody hands a name on.
static constexpr int most_hops = 3;

bool Aliases::at(Row target, std::uint32_t file, const FileFacts& facts, std::uint32_t ref) {
    const auto name = snap_.symbols().name(target);
    if (facts.str(facts.refs.name[ref]) == name) {
        return false;
    }
    if (file == snap_.row_file(target) && files_are_modules(facts.language)) {
        return false; // `from shop import Till as Base` beside `class Till(Base)`
    }
    return of(file, facts, ref).contains(name);
}

const std::vector<std::uint32_t>& Aliases::beside(Row target, std::uint32_t source) {
    const auto [known, fresh] = beside_.try_emplace({target, source});
    auto& files = known->second;
    if (!fresh) {
        return files;
    }
    const auto& g = snap_.graph();
    const auto& t = snap_.symbols();
    const auto own = g.entity(snap_.row_node(target));
    for (const QueryEdge& e : g.out(source)) {
        const NodeRef& to = g.ref(e.node);
        // An overload stands in the same file, and no import gives a member of a type.
        if (to.row != kNoIndex && to.file != snap_.row_file(target) && is_dependency(e.kind) &&
            t.name(to.row) == t.name(target) &&
            (t.parent[to.row] == kNoIndex ||
             !analysis::graph::names_type(t.kind[t.parent[to.row]])) &&
            std::ranges::find(own, e.node) == own.end()) {
            files.push_back(to.file);
        }
    }
    return files;
}

RefMeaning Aliases::which(Row target, std::uint32_t source, std::uint32_t file,
                          const FileFacts& facts, std::uint32_t ref) {
    const auto& others = beside(target, source);
    if (others.empty()) {
        return RefMeaning::of_edge;
    }
    const auto name = facts.str(facts.refs.name[ref]);
    const auto& imports = snap_.files()[file]->extracted->surface();
    const auto says = [&](std::uint32_t of) { // some import that binds the name, of file `of`
        const auto& rows = imports.imports;
        for (std::uint32_t i = 0; i < rows.size(); ++i) {
            const auto bound =
                std::span(rows.bound_names).subspan(rows.first_bound[i], rows.bound_count[i]);
            if (std::ranges::any_of(bound, [&](auto word) { return imports.str(word) == name; }) &&
                spec_names(imports.str(rows.spec[i]), snap_.files()[of]->path)) {
                return true;
            }
        }
        return false;
    };
    const bool own = says(snap_.row_file(target));
    const bool other = std::ranges::any_of(others, says);
    return own == other ? RefMeaning::open : own ? RefMeaning::subject : RefMeaning::another;
}

const Aliases::Names& Aliases::of(std::uint32_t file, const FileFacts& facts, std::uint32_t ref) {
    static const Names none;
    const auto receiver = facts.str(facts.refs.receiver[ref]);
    if (!receiver.empty() && receiver != analysis::extract::kLeftOperand) {
        return none; // `shop.start()` is a member's name, which no import gives
    }
    return facts.language == "elixir" ? module_names(file, facts, ref)
                                      : names(file, facts.str(facts.refs.name[ref]), most_hops);
}

const Aliases::Names& Aliases::module_names(std::uint32_t file, const FileFacts& facts,
                                            std::uint32_t ref) {
    static const Names none;
    const auto written = facts.str(facts.refs.name[ref]);
    if (!module_written(written)) {
        return none;
    }
    auto& modules =
        modules_.try_emplace(file, snap_.files()[file]->extracted->surface()).first->second;
    const auto [known, fresh] = modules.names.try_emplace(
        modules.aliases.whole(written, facts.refs.range[ref].bytes.begin));
    if (fresh) {
        known->second = {known->first, last_part(known->first)};
    }
    return known->second;
}

const Aliases::Imports& Aliases::imports_of(std::uint32_t file) {
    const auto [known, fresh] = imports_.try_emplace(file);
    Imports& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto& facts = snap_.files()[file]->extracted->surface();
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        out.passes = out.passes || (imports.reexport[i] != 0 && imports.bound_count[i] == 0);
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto bound = facts.str(imports.bound_names[imports.first_bound[i] + k]);
            const auto taken = facts.str(imports.exported_names[imports.first_bound[i] + k]);
            out.passes = out.passes || bound == "*";
            out.bound[bound].push_back(taken.empty() || taken == analysis::extract::kWholeModule
                                           ? taken_from(facts.str(imports.spec[i]), bound)
                                           : taken);
        }
    }
    for (const QueryEdge& e : snap_.graph().out(snap_.file_node(file))) {
        const NodeRef& to = snap_.graph().ref(e.node);
        if (e.kind == EdgeKind::imports && to.row == kNoIndex && to.file != file) {
            out.from.push_back(to.file);
        }
    }
    return out;
}

const Aliases::Names& Aliases::names(std::uint32_t file, std::string_view name, int hops) {
    static const Names none;
    if (hops == 0 || snap_.files()[file]->is_config()) {
        return none;
    }
    // Once: a package that hands on what a hundred files import is asked by each of them.
    const auto [known, fresh] = names_.try_emplace({file, hops, name});
    Names& out = known->second;
    // The last one hands nothing on: it binds the name itself, and most have no such word.
    if (!fresh || (hops == 1 && !analysis::extract::may_have(
                                    snap_.files()[file]->extracted->beside().words, name))) {
        return out;
    }
    const Imports& imports = imports_of(file);
    const auto handed_on = [&](std::string_view called) {
        for (const auto from : imports.from) {
            const Names& there = names(from, called, hops - 1);
            out.insert(there.begin(), there.end());
        }
    };
    if (const auto bound = imports.bound.find(name); bound != imports.bound.end()) {
        for (const auto called : bound->second) {
            out.insert(called);
            handed_on(called);
        }
    }
    if (imports.passes) {
        handed_on(name);
    }
    return out;
}

} // namespace ulsp::indexer
