#include "index/script_exports.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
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

Exports ScriptExports::of(const FileFacts& facts, std::uint32_t file, std::uint32_t import,
                          std::string_view item) {
    asking_ = file;
    own_ = &facts;
    follow(file, import, item, {});
    while (!next_.empty()) {
        const auto step = std::move(next_.back());
        next_.pop_back();
        look(step);
    }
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

void ScriptExports::follow(std::uint32_t file, std::uint32_t import, std::string_view item,
                           const std::string& rest) {
    const auto spec = facts(file).str(facts(file).imports.spec[import]);
    if (spec.starts_with(alias_of)) {
        auto [first, behind] = cut(spec.substr(alias_of.size()));
        if (!behind.empty() && !rest.empty()) {
            behind += '.';
        }
        go({.file = file, .item = std::move(first), .rest = behind + rest, .itself = true});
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
    for (const auto there : files) {
        go({.file = there, .item = std::string(item), .rest = rest});
    }
}

bool ScriptExports::taken(std::uint32_t file, std::string_view name, bool handed_on,
                          const std::string& rest) {
    const auto& imports = facts(file).imports;
    bool any = false;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            if ((imports.reexport[i] != 0) == handed_on && imports.bound_visible[at].empty() &&
                facts(file).str(imports.bound_names[at]) == name) {
                follow(file, i, exported_item(facts(file), i, at), rest);
                any = true;
            }
        }
    }
    return any;
}

ScriptExports::Own ScriptExports::own_of(std::uint32_t file, std::string_view name) const {
    const FileFacts& its = facts(file);
    const auto& defs = its.defs;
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
            up != kNone || (defs.modifiers[d] & analysis::extract::modifier::exported) != 0;
        (said ? out.handed : out.at_top).push_back(d);
    }
    if (out.at_top.size() > 1) { // `function open() {}` beside `api.open = function () {}`
        const auto& read = file == asking_ ? *own_ : snap_.files()[file]->extracted->facts();
        const auto all = std::exchange(out.at_top, {});
        for (const auto d : all) {
            const auto of =
                defs.kind[d] == DefKind::function ? assigned_to(read, d) : std::string_view{};
            const bool module = of == module_function || of == "module";
            out.in_a_value = out.in_a_value || (!module && !of.empty());
            if (module || of.empty()) {
                (module ? out.handed : out.at_top).push_back(d);
            }
        }
        if (out.at_top.empty() && out.handed.empty()) {
            out.at_top = all; // of several objects, and any may be the module's
        }
    }
    return out;
}

bool ScriptExports::add(std::uint32_t file, const Own& own, const std::string& rest) {
    const auto& defs = facts(file).defs;
    const auto& those = own.handed.empty() ? own.at_top : own.handed;
    for (const auto d : those) {
        if (rest.empty()) {
            out_.found.emplace(file, d);
            continue;
        }
        const auto whole =
            std::string(facts(file).str(defs.qualified_name[d])).append(".").append(rest);
        bool any = false;
        for (std::uint32_t m = 0; m < defs.size(); ++m) {
            if (facts(file).str(defs.qualified_name[m]) == whole) {
                out_.found.emplace(file, m);
                any = true;
            }
        }
        out_.unnamed = out_.unnamed || !any;
    }
    return !those.empty();
}

void ScriptExports::look(const Step& step) {
    const auto& [file, item, rest, itself] = step;
    if (!is_script(snap_.files()[file]->language())) {
        out_.unnamed = true; // `import Till from './Till.vue'`
        return;
    }
    if (item == kWholeModule) {
        if (rest.empty()) {
            out_.found.emplace(file, kNone);
        } else { // `import * as kit from './kit'; import make = kit.make`
            auto [first, behind] = cut(rest);
            go({.file = file, .item = std::move(first), .rest = std::move(behind)});
        }
        return;
    }
    if (itself) {
        if (!add(file, own_of(file, item), rest) && !taken(file, item, false, rest)) {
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
            go({.file = file,
                .item = std::string(its.str(aliases.target[a])),
                .rest = rest,
                .itself = true});
            said = true;
        }
    }
    if (said || taken(file, item, true, rest)) {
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
    if (!own.handed.empty() || stars.empty()) {
        out_.assumed = out_.assumed || (own.handed.empty() && own.in_a_value);
        add(file, own, rest);
        return;
    }
    for (const auto i : stars) { // what the file has and does not export, no import takes
        follow(file, i, item, rest);
    }
}

} // namespace ulsp::indexer
