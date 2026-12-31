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
    const auto& im = facts_.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto statement = StatementReader(text_, im.range[i].bytes).read();
        if (statement.from || statement.renamed) {
            continue;
        }
        const auto spec = facts_.str(im.spec[i]);
        const auto* name = names.at(statement.module.begin);
        packages_[first_of(spec)].loaded.push_back(
            {spec, name == nullptr ? LocalNames::kNoVariable : name->variable,
             still_gives_its_first(spec)});
        specs_.push_back(spec);
    }
    std::ranges::sort(specs_);
    const ImportRanges imports(facts_);
    for (const auto& use : names.uses()) {
        const auto package = packages_.find(use.name);
        if (package != packages_.end() && !imports.hold(use.position)) {
            package->second.said.push_back(
                {use.position, use.variable, use.write, modules_at(use.position, package->first)});
        }
    }
    names_ = std::move(names);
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
std::vector<std::pair<std::string_view, std::size_t>>
PythonUses::modules_at(std::size_t at, std::string_view first) const {
    const auto to_next = [&] {
        while (at < text_.size() &&
               std::string_view(" \t\r\n\f\\#").find(text_[at]) != std::string_view::npos) {
            at = text_[at] == '#' ? std::min(text_.find('\n', at), text_.size()) : at + 1;
        }
    };
    std::vector<std::pair<std::string_view, std::size_t>> out;
    std::string name(first);
    at += first.size();
    while (true) {
        const auto spec = std::ranges::lower_bound(specs_, std::string_view(name));
        if (spec == specs_.end() || !spec->starts_with(name)) {
            return out; // no import goes on like this
        }
        if (*spec == name) {
            out.emplace_back(*spec, at);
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
        for (const auto& [said, its_end] : use.modules) { // the shortest first
            const auto is_said = [&, name = said](const Loaded& other) {
                return other.spec == name && is_behind(other.variable, use.variable);
            };
            if (said == spec) {
                end = its_end;
            } else if (said.size() > spec.size() && std::ranges::any_of(loaded, is_said)) {
                end.reset(); // `app.till.desk`, which is another import's
            }
        }
        if (end && (here || same_first)) {
            if (text_.substr(use.at, *end - use.at).find('#') != std::string_view::npos) {
                return "`" + std::string(spec) + "` is used with a comment in its name";
            }
            edits.push_back({use.at, static_cast<std::uint32_t>(*end), std::string(to)});
        } else if (end || (here && (use.write || (!kept && !same_first)))) {
            return "`" + std::string(first) + "` is used here for more than this module";
        }
    }
    return {};
}

} // namespace ulsp::edit::detail
