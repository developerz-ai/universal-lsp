#include "index/aliases.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/type_hints.hpp"
#include "index/name_subject.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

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

const Aliases::Names& Aliases::of(std::uint32_t file, const FileFacts& facts, std::uint32_t ref) {
    static const Names none;
    const auto receiver = facts.str(facts.refs.receiver[ref]);
    if (!receiver.empty() && receiver != analysis::extract::kLeftOperand) {
        return none; // `shop.start()` is a member's name, which no import gives
    }
    return names(file, facts.str(facts.refs.name[ref]), most_hops);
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
