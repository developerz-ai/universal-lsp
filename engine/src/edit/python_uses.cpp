#include "edit/python_uses.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "edit/move_leads.hpp"
#include "edit/python_roots.hpp"
#include "edit/python_statement.hpp"
#include "edit/text_places.hpp"

#include <algorithm>
#include <set>

namespace ulsp::edit::detail {
namespace {

using analysis::parse::LocalNames;

std::string_view first_of(std::string_view dotted) {
    return dotted.substr(0, dotted.find('.'));
}

} // namespace

void PythonUses::read() {
    is_read_ = true;
    const auto* language = layouts_.languages.find("python");
    const auto query = language == nullptr ? nullptr : language->names_query();
    if (query == nullptr) {
        return;
    }
    const auto tree = analysis::parse::parse({language->ts_language(), text_, nullptr, {}}, {});
    if (!tree) {
        return;
    }
    analysis::parse::RunResult result;
    auto names = LocalNames::build(*query, ts_tree_root_node(tree.value().get()), text_,
                                   {.match_limit = 0xFFFF, .stop = {}, .locals = nullptr}, result);
    if (result.exceeded_match_limit) {
        return;
    }
    names_ = std::move(names);
    const auto& im = facts_.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto statement = StatementReader(text_, im.range[i].bytes).read();
        if (statement.from || statement.renamed) {
            continue;
        }
        const auto spec = facts_.str(im.spec[i]);
        const auto* name = names_->at(statement.module.begin);
        packages_[first_of(spec)].loaded.push_back(
            {spec, name == nullptr ? LocalNames::kNoVariable : name->variable,
             still_gives_its_first(spec)});
    }
    for (auto& [first, package] : packages_) {
        std::ranges::stable_sort(package.loaded, {}, &Loaded::spec);
    }
    const ImportRanges imports(facts_);
    for (const auto& use : names_->uses()) {
        const auto package = packages_.find(use.name);
        if (package != packages_.end() && !imports.hold(use.position)) {
            package->second.said.push_back(
                {use.position, use.variable, use.write, modules_at(package->second, use)});
        }
    }
}

/// `import app.lamp` gives no `app` once lamp.py is in desk/. A moved `import app` is written as
/// `import desk as app`.
bool PythonUses::still_gives_its_first(std::string_view spec) const {
    const auto first = first_of(spec);
    if (first == spec) {
        return true;
    }
    const auto files = Leads::lead(layouts_.before,
                                   {.language = "python",
                                    .importer = importer_,
                                    .spec = spec,
                                    .taken = {},
                                    .facts = &facts_},
                                   ImportStyle::python, false)
                           .files;
    return std::ranges::none_of(files, [&](const std::string& file) {
        const auto there = path_after(layouts_.moves, file);
        const auto place = python_place(file, spec, {});
        if (there == file || !place) {
            return false;
        }
        const auto package = place->root + (place->root.empty() ? "" : "/") + std::string(first);
        return !there.starts_with(package + "/");
    });
}

/// Around the dots of a name Python takes blanks, line breaks and comments: `app . till`.
std::vector<PythonUses::Module> PythonUses::modules_at(const Package& package,
                                                       const LocalNames::Use& use) const {
    const auto& loaded = package.loaded;
    std::size_t at = use.end();
    const auto to_next = [&] {
        while (at < text_.size() &&
               std::string_view(" \t\r\n\f\\#").find(text_[at]) != std::string_view::npos) {
            at = text_[at] == '#' ? std::min(text_.find('\n', at), text_.size()) : at + 1;
        }
    };
    std::vector<Module> out;
    std::string name(use.name);
    while (true) {
        auto by = std::ranges::lower_bound(loaded, std::string_view(name), {}, &Loaded::spec);
        if (by == loaded.end() || !by->spec.starts_with(name)) {
            return out; // no import goes on like this
        }
        if (by->spec == name) {
            Module said{by->spec, at};
            for (; by != loaded.end() && by->spec == name && !said.here; ++by) {
                said.here = is_behind(by->variable, use.variable);
            }
            out.push_back(said);
        }
        to_next();
        if (at == text_.size() || text_[at] != '.') {
            return out;
        }
        ++at;
        to_next();
        const auto rest = text_.substr(at);
        const auto part = rest.substr(
            0, static_cast<std::size_t>(std::ranges::find_if_not(rest, name_char) - rest.begin()));
        (name += '.') += part;
        at += part.size();
    }
}

bool PythonUses::is_behind(std::uint32_t outer, std::uint32_t variable) const {
    if (outer == variable) {
        return true;
    }
    if (!names_) {
        return false;
    }
    const auto variables = names_->variables();
    if (outer >= variables.size() || variable >= variables.size()) {
        return false;
    }
    const auto scopes = names_->index().scopes();
    for (auto at = variables[variable].scope; scopes[at].parent != at;) {
        at = scopes[at].parent;
        if (at == variables[outer].scope) {
            return !scopes[at].own; // a class shows its names to no method
        }
    }
    return false;
}

std::string PythonUses::rename(std::uint32_t module, std::string_view spec, std::string_view to,
                               std::vector<TextEdit>& edits) {
    if (!is_read_) {
        read();
    }
    const auto* own = names_ ? names_->at(module) : nullptr;
    const auto first = first_of(spec);
    const auto package = packages_.find(first);
    if (own == nullptr || package == packages_.end()) {
        return "its uses are not told apart";
    }
    const bool same_first = first_of(to) == first;
    const auto now = first_of(to);
    std::set<std::uint32_t> others; // variables called `desk` that no import of that package binds
    const auto variables = names_->variables();
    const auto there = packages_.find(now);
    for (std::uint32_t v = 0; v < variables.size() && !same_first; ++v) {
        if (variables[v].name == now &&
            (there == packages_.end() ||
             std::ranges::find(there->second.loaded, v, &Loaded::variable) ==
                 there->second.loaded.end())) {
            others.insert(v);
        }
    }
    const auto is_taken = [&](std::uint32_t at) {
        return !others.empty() && std::ranges::any_of(names_->visible(at), [&](std::uint32_t v) {
            return others.contains(v);
        });
    };
    std::string taken =
        "`" + std::string(now) + "` means something else where `" + std::string(spec) + "` is used";
    if (is_taken(module)) { // the import itself would bind it anew
        return taken;
    }
    bool kept = false;                           // another import still gives the code here `app`
    std::set<std::uint32_t> held{own->variable}; // each variable that holds that `app`
    const auto& loaded = package->second.loaded;
    for (const auto& other : loaded) {
        if (other.spec != spec) { // else it says its own uses
            held.insert(other.variable);
            kept = kept || (other.stays && is_behind(other.variable, own->variable));
        }
    }
    for (const auto& use : package->second.said) {
        if (!held.contains(use.variable)) {
            continue;
        }
        const bool here = use.variable == own->variable;
        std::optional<std::size_t> end;
        bool another = false; // it says the module of another import, and is written with that
        for (const auto& each : use.modules) {
            if (each.spec == spec) {
                end = each.end;
            } else if (each.here) {
                another = true;
                if (each.spec.size() > spec.size()) {
                    end.reset(); // `app.till.desk`
                }
            }
        }
        if (end && (here || same_first)) {
            if (text_.substr(use.at, *end - use.at).find('#') != std::string_view::npos) {
                return "`" + std::string(spec) + "` is used with a comment in its name";
            }
            if (is_taken(use.at)) { // `def run(desk):`
                return taken;
            }
            edits.push_back({use.at, static_cast<std::uint32_t>(*end), std::string(to)});
        } else if (end || (here && (use.write || (!kept && !another && !same_first)))) {
            return "`" + std::string(first) + "` is used here for more than this module";
        }
    }
    return {};
}

} // namespace ulsp::edit::detail
