#include "lsp/renamed_here.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/core/path_encoding.hpp"
#include "index/name_syntax.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/module_exports.hpp"
#include "lsp/rename_modules.hpp"
#include "lsp/type_imports.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <span>
#include <utility>

namespace ulsp::lsp::detail {

namespace fs = std::filesystem;

namespace {

/// Whether every file of a package or a namespace, wherever it is, has what that declares by the
/// bare name. Of Go a package is a directory.
bool spans_folders(std::string_view language) {
    constexpr std::array<std::string_view, 5> those{"java", "kotlin", "scala", "csharp", "php"};
    return std::ranges::find(those, language) != those.end();
}

} // namespace

Here::Here(Service& service, const std::vector<Symbol>& symbols, const indexer::SnapshotPtr& own,
           std::stop_token stop)
    : service_(service), folders_(service.folders()), symbols_(symbols), snap_(own),
      stop_(std::move(stop)), folder_(symbols.front().folder), packages_(folder_->root.string()) {
    const indexer::IndexSnapshot& snap = *snap_;
    for (const auto& record : snap.files()) {
        if (record->is_config()) {
            (void)packages_.set(record->path, record->config);
        }
    }
    names_.insert(core::path_to_utf8(folder_->root.filename()));
    for (const Symbol& symbol : symbols) {
        const auto& path = symbol.view ? symbol.view->path() : std::nullopt;
        const auto hit = path ? folders_.locate(*path) : std::nullopt;
        const std::string relative = hit ? hit->relative
                                     : symbol.row != kNoRow
                                         ? snap.files()[snap.row_file(symbol.row)]->path
                                         : std::string();
        for (const auto& part : core::path_from_utf8(relative)) {
            names_.insert(core::path_to_utf8(part.stem()));
        }
        const FileFacts& facts =
            symbol.view ? symbol.view->facts(stop_)
                        : snap.files()[snap.row_file(symbol.row)]->extracted->surface();
        if (spans_folders(facts.language)) {
            std::ranges::move(
                packages_around(facts, symbol.view ? symbol.def : snap.row_def(symbol.row)),
                std::inserter(shared_, shared_.end()));
        }
    }
}

bool Here::may_hand_on(std::string_view language, std::string_view words) const {
    return (script(language) || language == "python") &&
           std::ranges::any_of(names_, [&](const std::string& name) {
               return !name.empty() && analysis::extract::may_have(words, name);
           });
}

Leads Here::leads(const Folder& folder, std::string_view importer, std::string_view spec) const {
    if (is_relative(spec)) {
        const auto path = place_of(folder, importer, spec);
        // `../../shop` is the folder itself, whose index.ts or package.json says the rest.
        const auto hit = folders_.locate(path);
        return path == folder_->root || (hit && hit->folder == folder_) ? Leads::there
                                                                        : Leads::away;
    }
    // `@shop/desk` of `@shop/desk/till`.
    const auto first = spec.find('/');
    const auto end = spec.starts_with('@') && first != std::string_view::npos
                         ? spec.find('/', first + 1)
                         : first;
    if (packages_.package_named(spec.substr(0, end)) != nullptr) {
        return Leads::there;
    }
    if (std::ranges::any_of(shared_, [&](const std::string& package) {
            return spec.starts_with(package); // `using Acme;`, `import acme.Till;`
        })) {
        return Leads::perhaps;
    }
    return std::ranges::any_of(names_,
                               [&](const std::string& name) {
                                   return !name.empty() && indexer::has_word(spec, name);
                               })
               ? Leads::perhaps
               : Leads::away;
}

bool Here::sees_it(const FileFacts& facts) const {
    if (shared_.contains(facts.package)) {
        return true;
    }
    for (std::uint32_t def = 0; !shared_.empty() && def < facts.defs.size(); ++def) {
        if (facts.defs.kind[def] == analysis::extract::DefKind::module &&
            shared_.contains(std::string(facts.str(facts.defs.qualified_name[def])))) {
            return true;
        }
    }
    auto crate = core::path_to_utf8(folder_->root.filename());
    std::ranges::replace(crate, '-', '_');
    for (std::uint32_t r = 0; facts.language == "rust" && r < facts.refs.size(); ++r) {
        const auto path = facts.str(facts.refs.receiver[r]);
        if (facts.refs.receiver_is_path[r] != 0 && path.substr(0, path.find(':')) == crate) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> Here::packages_around(const FileFacts& facts, std::uint32_t def) {
    std::vector<std::string> out;
    if (!facts.package.empty()) {
        out.push_back(facts.package);
    }
    for (; def != kNone; def = facts.defs.parent[def]) {
        if (facts.defs.kind[def] == analysis::extract::DefKind::module) {
            out.emplace_back(facts.str(facts.defs.qualified_name[def]));
        }
    }
    return out;
}

Has Here::script_has(const Folder& folder, std::string_view importer, std::string_view spec,
                     std::string_view name) const {
    const auto hit =
        is_relative(spec) ? folders_.locate(place_of(folder, importer, spec)) : std::nullopt;
    if (!hit || hit->folder != folder_ || hit->relative.empty()) {
        return Has::untold;
    }
    // As a file beside it would write it.
    const auto cut = hit->relative.rfind('/') + 1; // npos + 1 is 0
    const Context beside{folder_, hit->relative.substr(0, cut) + "importer.ts", snap_,
                         std::nullopt};
    const auto own = "./" + hit->relative.substr(cut);
    const auto its = exported_by(service_, beside, own, name, stop_).targets;
    if (its.empty()) {
        return module_itself(service_, beside, own, stop_) ? Has::nothing : Has::untold;
    }
    const auto ours = std::ranges::count_if(its, [&](const Symbol& each) {
        return std::ranges::any_of(
            symbols_, [&](const Symbol& symbol) { return same_definition(each, symbol); });
    });
    const std::string_view spelled = own;
    const auto files = module_files(service_, beside, std::span(&spelled, 1), stop_);
    const auto module = source_view(service_, beside, files.front());
    return ours == 0 ? Has::another
           : std::cmp_equal(ours, its.size()) && module && exports_by_its_name(*module, name)
               ? Has::exported
               : Has::ours;
}

Has Here::python_has(std::string_view spec, std::string_view name) const {
    const auto ends_in = [](std::string_view whole, std::string_view end) {
        return whole.ends_with(end) &&
               (whole.size() == end.size() || whole[whole.size() - end.size() - 1] == '.');
    };
    const auto root = core::path_to_utf8(folder_->root.filename());
    auto out = Has::untold;
    for (const auto& record : snap_->files()) {
        if (record->is_config() || record->language() != "python") {
            continue;
        }
        std::string path = root + "/" + record->path.substr(0, record->path.rfind('.'));
        path.resize(path.size() - (path.ends_with("/__init__") ? 9U : 0U));
        std::ranges::replace(path, '/', '.');
        if (!ends_in(path, spec) && !ends_in(spec, path)) {
            continue;
        }
        const auto open = open_view(service_, *folder_, record->path);
        const FileFacts& facts = open ? open->facts(stop_) : record->extracted->surface();
        const bool ours = std::ranges::any_of(symbols_, [&](const Symbol& symbol) {
            return symbol.row != kNoRow ? snap_->files()[snap_->row_file(symbol.row)] == record
                                        : symbol.view == open;
        });
        if (ours || !declares_alone(facts, name)) {
            return Has::untold;
        }
        out = Has::another;
    }
    return out;
}

bool Here::declares_alone(const FileFacts& facts, std::string_view name) {
    const auto& defs = facts.defs;
    bool declared = false;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        declared = declared || (defs.parent[d] == kNone && facts.str(defs.name[d]) == name);
    }
    return declared && std::ranges::none_of(facts.imports.bound_names, [&](const auto& bound) {
               return facts.str(bound) == name || facts.str(bound) == "*";
           });
}

bool Here::is_relative(std::string_view spec) {
    return spec == "." || spec == ".." || spec.starts_with("./") || spec.starts_with("../");
}

fs::path Here::place_of(const Folder& folder, std::string_view importer, std::string_view spec) {
    const auto from = (folder.root / core::path_from_utf8(importer)).parent_path();
    auto path = (from / core::path_from_utf8(spec)).lexically_normal();
    return path.has_filename() ? path : path.parent_path(); // `../../shop/`
}

Has Here::has(const Importer& from, std::string_view spec, std::string_view name) const {
    return script(from.facts.language)       ? script_has(from.folder, from.path, spec, name)
           : from.facts.language == "python" ? python_has(spec, name)
                                             : Has::untold;
}

} // namespace ulsp::lsp::detail
