#include "index/script_exports.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <iterator>
#include <span>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::kWholeModule;

namespace {

constexpr std::string_view default_export = "default";
constexpr std::string_view alias_of = "namespace "; // how `import make = Button.make` says it

/// `import a = b.x; import b = a.x;` asks for ever more.
constexpr std::size_t longest_path = 256;

std::pair<std::string, std::string> cut(std::string_view path) {
    const auto first = path.substr(0, path.find('.'));
    return {std::string(first), std::string(path.substr(std::min(first.size() + 1, path.size())))};
}

} // namespace

bool kept_inside(const FileFacts& facts, std::string_view name) {
    if (!is_script(facts.language)) {
        return false;
    }
    const auto called = [&](const auto& each) { return facts.str(each) == name; };
    const auto& imports = facts.imports;
    bool handed_on = false;
    for (std::uint32_t i = 0; i < imports.size() && !handed_on; ++i) {
        const auto bound =
            std::span(imports.bound_names).subspan(imports.first_bound[i], imports.bound_count[i]);
        handed_on =
            imports.reexport[i] != 0 && (bound.empty() || std::ranges::any_of(bound, called));
    }
    if (!handed_on || std::ranges::any_of(facts.namespace_aliases->name, called)) {
        return false; // or `export { Door }`
    }
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if ((facts.defs.modifiers[d] & analysis::extract::modifier::exported) != 0 &&
            facts.defs.parent[d] == kNone && called(facts.defs.name[d])) {
            return false;
        }
    }
    return true;
}

std::string_view exported_item(const FileFacts& facts, std::uint32_t import, std::uint32_t at) {
    const auto& imports = facts.imports;
    const auto exported = facts.str(imports.exported_names[at]);
    const bool by_default =
        (imports.conditional[import] & analysis::extract::Imports::kDefault) != 0;
    return !exported.empty() ? exported : by_default ? default_export : std::string_view{};
}

bool without_a_name(const FileFacts& facts, std::uint32_t import, std::uint32_t at) {
    return exported_item(facts, import, at).empty() &&
           !facts.str(facts.imports.spec[import]).starts_with(alias_of);
}

bool gives_another(std::string_view name, std::string_view as) {
    const auto none = [](std::string_view each) {
        return each.empty() || each == default_export || each == kWholeModule;
    };
    return name != as && !none(name) && !none(as);
}

Exports ScriptExports::of(const FileFacts& facts, std::uint32_t file, std::uint32_t import,
                          std::string_view item, std::string rest) {
    asking_ = file;
    own_ = &facts;
    follow({.file = file, .item = {}, .rest = std::move(rest)}, import, item);
    return all();
}

Exports ScriptExports::of_module(const FileFacts& facts, std::uint32_t file, std::string_view spec,
                                 std::string_view item) {
    asking_ = file;
    own_ = &facts;
    for (const auto there : NamedFiles(snap_, file, root_).of(spec)) {
        go({.file = there, .item = std::string(item), .rest = {}});
    }
    return all();
}

Exports ScriptExports::all() {
    while (!next_.empty()) {
        const auto step = std::move(next_.back());
        next_.pop_back();
        look(step);
    }
    if (out_.found.empty()) {
        for (const auto& step : unsaid_) {
            hand_out(step, own_of(step.file, step.item));
        }
    }
    std::ranges::set_difference(out_.found, by_name_,
                                std::inserter(out_.renamed, out_.renamed.end()));
    return std::move(out_);
}

const FileFacts& ScriptExports::facts(std::uint32_t file) const {
    return file == asking_ ? *own_ : snap_.files()[file]->extracted->surface();
}

void ScriptExports::go(Step step) {
    if (step.rest.size() > longest_path) {
        out_.unnamed = true;
    } else if (seen_.insert(step).second) {
        next_.push_back(std::move(step));
    }
}

void ScriptExports::follow(const Step& step, std::uint32_t import, std::string_view item) {
    const auto& [file, _, rest, itself, renamed, by_star] = step;
    const auto spec = facts(file).str(facts(file).imports.spec[import]);
    if (spec.starts_with(alias_of)) {
        auto [first, behind] = cut(spec.substr(alias_of.size()));
        if (!behind.empty() && !rest.empty()) {
            behind += '.';
        }
        go({.file = file,
            .item = std::move(first),
            .rest = behind + rest,
            .itself = true,
            .renamed = renamed});
        return;
    }
    if (item.empty()) { // `const go = require("./go")`: whatever that module is made of
        out_.unnamed = true;
        return;
    }
    const auto files = named_.try_emplace(file, snap_, file, root_).first->second.of(spec);
    if (files.empty()) {
        out_.away.emplace(spec, item);
    }
    // `run.js` beside `run.d.ts` is one module, and each says a part of it.
    const bool alone = files.size() == 1;
    for (const auto there : files) {
        go({.file = there,
            .item = std::string(item),
            .rest = rest,
            .renamed = renamed,
            .by_star = by_star && alone});
    }
}

bool ScriptExports::taken(const Step& step, bool handed_on) {
    const auto& its = facts(step.file);
    const auto& imports = its.imports;
    bool any = false;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            if ((imports.reexport[i] != 0) == handed_on && imports.bound_visible[at].empty() &&
                its.str(imports.bound_names[at]) == step.item) {
                const auto item = exported_item(its, i, at);
                auto from = step;
                from.by_star = false;
                from.renamed =
                    step.renamed || (step.rest.empty() && gives_another(item, step.item));
                follow(from, i, item);
                any = true;
            }
        }
    }
    return any;
}

ScriptExports::Own ScriptExports::own_of(std::uint32_t file, std::string_view name) const {
    const FileFacts& its = facts(file);
    const auto& defs = its.defs;
    const auto defaults = its.declared_defaults();
    Own out;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (its.str(defs.name[d]) != name || its.ambient_module(d) != kNone) {
            continue;
        }
        const auto up = defs.parent[d];
        if (up != kNone && its.str(defs.name[up]) != module_function) {
            out.in_a_value = out.in_a_value || defs.kind[up] == DefKind::constant ||
                             defs.kind[up] == DefKind::variable;
            continue;
        }
        const bool said =
            up != kNone || ((defs.modifiers[d] & analysis::extract::modifier::exported) != 0 &&
                            !std::ranges::binary_search(defaults, d));
        (said ? out.handed : out.at_top).push_back(d);
    }
    if (out.at_top.size() > 1) { // `function open() {}` beside `api.open = function () {}`
        const auto all = std::exchange(out.at_top, {});
        for (const auto d : all) {
            const bool module = analysis::extract::given_to(its, d) == analysis::extract::kExports;
            const bool alone = !analysis::extract::given_alone(its, d).empty();
            out.in_a_value = out.in_a_value || (!module && alone);
            if (module || !alone) {
                (module ? out.handed : out.at_top).push_back(d);
            }
        }
        if (out.at_top.empty() && out.handed.empty()) {
            out.at_top = all; // of several objects, and any may be the module's
        }
    }
    return out;
}

bool ScriptExports::add(const Step& step, const Own& own) {
    const auto& [file, _, rest, itself, renamed, by_star] = step;
    const auto& defs = facts(file).defs;
    const auto& those = own.handed.empty() ? own.at_top : own.handed;
    const auto found = [&, of = file, by_name = !renamed](std::uint32_t def) {
        out_.found.emplace(of, def);
        if (by_name) {
            by_name_.emplace(of, def);
        }
    };
    for (const auto d : those) {
        if (rest.empty()) {
            found(d);
            continue;
        }
        const auto whole =
            std::string(facts(file).str(defs.qualified_name[d])).append(".").append(rest);
        bool any = false;
        for (std::uint32_t m = 0; m < defs.size(); ++m) {
            if (facts(file).str(defs.qualified_name[m]) == whole) {
                found(m);
                any = true;
            }
        }
        out_.unnamed = out_.unnamed || !any;
    }
    return !those.empty();
}

void ScriptExports::hand_out(const Step& step, const Own& own) {
    out_.assumed = out_.assumed || (own.handed.empty() && own.in_a_value);
    add(step, own);
}

void ScriptExports::look(const Step& step) {
    const auto& [file, item, rest, itself, renamed, by_star] = step;
    if (!is_script(snap_.files()[file]->language())) {
        out_.unnamed = true; // `import Till from './Till.vue'`
        return;
    }
    if (item == kWholeModule) {
        if (rest.empty()) {
            out_.found.emplace(file, kNone);
            by_name_.emplace(file, kNone);
        } else { // `import * as kit from './kit'; import make = kit.make`
            auto [first, behind] = cut(rest);
            go({.file = file,
                .item = std::move(first),
                .rest = std::move(behind),
                .renamed = renamed});
        }
        return;
    }
    if (itself) {
        if (!add(step, own_of(file, item)) && !taken(step, false)) {
            out_.unnamed = true;
        }
        return;
    }
    if (rest.empty()) {
        out_.asked.emplace(file, item);
    }
    const FileFacts& its = facts(file);
    const auto& aliases = *its.namespace_aliases; // `export { open as run }`, `export default open`
    bool said = false;
    for (std::uint32_t a = 0; a < aliases.size(); ++a) {
        if (its.str(aliases.name[a]) == item) {
            const auto target = its.str(aliases.target[a]);
            go({.file = file,
                .item = std::string(target),
                .rest = rest,
                .itself = true,
                .renamed = renamed || (rest.empty() && gives_another(target, item))});
            said = true;
        }
    }
    if (said || taken(step, true)) {
        return;
    }
    if (item == default_export) { // which no `export *` hands on
        out_.unnamed = true;
        return;
    }
    std::vector<std::uint32_t> stars;
    for (std::uint32_t i = 0; i < its.imports.size(); ++i) {
        if (its.imports.reexport[i] != 0 && its.imports.bound_count[i] == 0) {
            stars.push_back(i);
        }
    }
    const auto own = own_of(file, item);
    if (by_star && own.handed.empty() && stars.empty()) {
        unsaid_.push_back(step);
        return;
    }
    if (!own.handed.empty() || stars.empty()) {
        hand_out(step, own);
        return;
    }
    auto from = step;
    from.by_star = true;
    for (const auto i : stars) { // what the file has and does not export, no import takes
        follow(from, i, item);
    }
}

} // namespace ulsp::indexer
