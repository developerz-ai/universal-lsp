// Imports that lead nowhere here and have the name of what moves. The resolver does not read every
// place where a name for a path is made: a bundler's aliases, a tsconfig.json by another name, the
// directory a tool is started in. So the path is compared, and what fits is told, not followed.
#include "edit/move_leads.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/path_encoding.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <system_error>

namespace ulsp::edit::detail {
namespace {

using analysis::resolve::ImportText;

std::string_view without_ending(std::string_view path) {
    const auto name = name_of(path);
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0
               ? path
               : path.substr(0, path.size() - name.size() + dot);
}

/// `till.js` said for till.ts: what a script may write behind the name of a module.
std::string_view without_script_ending(std::string_view path) {
    constexpr std::array<std::string_view, 11> endings{
        ".d.ts", ".js", ".ts", ".jsx", ".tsx", ".mjs", ".cjs", ".mts", ".cts", ".vue", ".svelte"};
    for (const auto ending : endings) {
        if (path.ends_with(ending)) {
            return path.substr(0, path.size() - ending.size());
        }
    }
    return path;
}

/// `path` is `whole` or the last parts of it.
bool ends_path(std::string_view whole, std::string_view path) {
    return whole.ends_with(path) &&
           (whole.size() == path.size() || whole[whole.size() - path.size() - 1] == '/');
}

std::string_view behind_first(std::string_view path) {
    const auto slash = path.find('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
}

/// Adds the packages that the package.json `text` asks for to `names`; of one that does not parse
/// none. A script or an option may be called like the first word of an import.
void add_asked_for(const std::string& text, std::set<std::string>& names) {
    const core::YyjsonDoc doc(yyjson_read(text.data(), text.size(), YYJSON_READ_NOFLAG));
    auto* const root = yyjson_doc_get_root(doc.get());
    for (const char* field :
         {"dependencies", "devDependencies", "peerDependencies", "optionalDependencies"}) {
        auto each = yyjson_obj_iter_with(yyjson_obj_get(root, field));
        for (auto* name = yyjson_obj_iter_next(&each); name != nullptr;
             name = yyjson_obj_iter_next(&each)) {
            names.emplace(yyjson_get_str(name), yyjson_get_len(name));
        }
    }
}

} // namespace

MovedNames::MovedNames(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                       const Layouts& layouts, const MoveRequest& request)
    : root_(root) {
    std::vector<std::string> directories;
    const auto moves = [&](std::string_view path) {
        return path_after(request.moves, path) != path;
    };
    for (const auto& file : snap.files()) {
        if (file->is_config()) {
            if (name_of(file->path) == "package.json") {
                packages_.emplace(directory_of(file->path), &file->config);
            }
            continue;
        }
        if (!moves(file->path)) {
            continue;
        }
        add(file->path, file->path);
        add(without_ending(file->path), file->path);
        const auto stem = name_of(without_ending(file->path));
        if (stem == "index" || stem == "__init__" || stem == "_index") {
            add(directory_of(file->path), file->path);
        } else if (stem.starts_with('_')) { // a partial of Sass
            const auto dir = directory_of(file->path);
            add(std::string(dir) + (dir.empty() ? "" : "/") + std::string(stem.substr(1)),
                file->path);
        }
        // Without an __init__.py a directory is a package all the same.
        for (auto dir = directory_of(file->path);
             file->language() == "python" && !dir.empty() && moves(dir); dir = directory_of(dir)) {
            if (std::string at(dir); std::ranges::find(directories, at) == directories.end()) {
                directories.push_back(at);
                if (!layouts.before.has(at + "/__init__.py")) {
                    add(at, at);
                }
            }
        }
    }
    for (const auto& path : request.beside) {
        add(path, path);
    }
}

void MovedNames::add(std::string_view path, const std::string& file) {
    if (!path.empty()) {
        names_.emplace(name_of(path), Named{std::string(path), file});
    }
}

const MovedNames::Named* MovedNames::ending_in(std::string_view path) const {
    const auto [first, last] = names_.equal_range(name_of(path));
    for (auto each = first; each != last && !path.empty(); ++each) {
        if (ends_path(each->second.path, path)) {
            return &each->second;
        }
    }
    return nullptr;
}

/// `name` is a package that somebody else publishes: `importer` is in one that asks for it, or it
/// is there for that file, which it may not be for another.
bool MovedNames::known_package(const std::string& name, std::string_view importer) const {
    return asked_for(name, importer) || installed(name, directory_of(importer));
}

/// The package.json of a directory further up counts too: what it asks for is in a node_modules
/// there, where Node looks as well. One beside or below says nothing of the file.
bool MovedNames::asked_for(const std::string& name, std::string_view importer) const {
    for (auto dir = directory_of(importer);; dir = directory_of(dir)) {
        if (const auto package = packages_.find(dir); package != packages_.end()) {
            const auto [known, first] = asked_for_.try_emplace(package->first);
            if (first) {
                add_asked_for(*package->second, known->second);
            }
            if (known->second.contains(name)) {
                return true;
            }
        }
        if (dir.empty()) {
            return false;
        }
    }
}

bool MovedNames::installed(const std::string& name, std::string_view directory) const {
    std::vector<bool*> below; // which have it if the one above them does
    bool out = false;
    for (auto dir = directory;; dir = directory_of(dir)) {
        const auto [known, first] = installed_.try_emplace({std::string(dir), name}, false);
        if (!first) {
            out = known->second;
            break;
        }
        below.push_back(&known->second);
        std::error_code ec;
        out = std::filesystem::exists(
            root_ / core::path_from_utf8(dir) / "node_modules" / core::path_from_utf8(name), ec);
        if (out || dir.empty()) {
            break;
        }
    }
    for (bool* each : below) {
        *each = out;
    }
    return out;
}

MovedNames::Fit MovedNames::script(std::string_view spec, std::string_view importer,
                                   std::string& what) const {
    while (spec.ends_with('/')) {
        spec.remove_suffix(1);
    }
    const auto bare = without_script_ending(spec);
    const auto fits = [&](std::string_view path) {
        const auto* found = ending_in(path);
        what = found == nullptr ? "" : found->file;
        return found != nullptr;
    };
    if (spec.starts_with('.')) { // of a place where nothing is: `rootDirs` lays two over another
        const auto place = joined(directory_of(importer), bare).value_or("");
        auto said = bare;
        while (said.starts_with("./") || said.starts_with("../")) {
            said = behind_first(said);
        }
        if (place.empty() || !fits(said)) {
            return Fit::none;
        }
        for (const std::string_view ending :
             {"", ".ts", ".tsx", ".js", ".jsx", ".d.ts", ".json", "/index.ts", "/index.tsx",
              "/index.js", "/index.jsx", "/index.mjs", "/index.cjs", "/index.d.ts", "/index.json",
              "/package.json"}) {
            std::error_code ec; // a directory by itself is no module
            const auto file = std::string(place).append(ending);
            if (std::filesystem::is_regular_file(root_ / core::path_from_utf8(file), ec)) {
                return Fit::none; // it is there, and not indexed
            }
        }
        return Fit::may;
    }
    auto package = spec.substr(0, spec.find('/'));
    if (spec.starts_with('@') && package.size() > 1 && package.size() < spec.size()) {
        package = spec.substr(0, spec.find('/', package.size() + 1));
    }
    const auto rest = behind_first(bare);
    auto out = Fit::none;
    if (rest.empty()) {
        out = fits(bare) ? Fit::may : Fit::none;
    } else if (fits(rest)) {
        const auto first = bare.substr(0, bare.find('/'));
        const bool alias = first == "@" || first.starts_with('~') || first.starts_with('#');
        // Where packages are asked for by name, what is not asked for is none.
        out = alias || !packages_.empty() ? Fit::does : Fit::may;
    } else if (bare.starts_with('@') && fits(behind_first(rest))) {
        out = Fit::may; // `@acme/shop/till` of a workspace's packages: the last word alone
    }
    // Asked last: the first time a package.json is read.
    return out != Fit::none && known_package(std::string(package), importer) ? Fit::none : out;
}

MovedNames::Fit MovedNames::python(const ImportText& text, const Lead& was,
                                   std::string& what) const {
    std::string base;
    const bool relative = text.spec.starts_with('.');
    if (relative) {
        base = python_path(text.importer, text.spec).value_or("");
    } else {
        base = text.spec;
        std::ranges::replace(base, '.', '/');
        if (analysis::resolve::of_pythons_library(
                std::string_view(base).substr(0, base.find('/')))) {
            return Fit::none;
        }
    }
    auto out = Fit::none;
    const auto look = [&](const std::string& module) {
        const auto* found = ending_in(module);
        if (found == nullptr || (relative && found->path != module)) {
            return;
        }
        const bool placed = std::ranges::any_of(was.files, [&](const std::string& file) {
            return file == found->file || file.starts_with(found->file + "/");
        });
        // A file that the resolver found by this name elsewhere is what it means.
        const bool elsewhere = std::ranges::any_of(was.files, [&](const std::string& file) {
            const auto stem = without_ending(file);
            return ends_path(name_of(stem) == "__init__" ? directory_of(file) : stem, module);
        });
        if (placed || elsewhere) {
            return;
        }
        what = found->file;
        out = relative || module.find('/') != std::string::npos ? Fit::does
              : out == Fit::none                                ? Fit::may
                                                                : out;
    };
    look(base);
    for (const auto name : text.taken) {
        look(base + (base.empty() ? "" : "/") + std::string(name));
    }
    return out;
}

MovedNames::Fit MovedNames::path(const ImportText& text, ImportStyle style,
                                 std::string& what) const {
    std::string spec(text.spec);
    if (spec.starts_with('.') || text.relative || is_from_here(text) ||
        spec.find("//") != std::string::npos) {
        return Fit::none;
    }
    spec.erase(0, spec.starts_with('/') ? 1 : 0);
    if (text.language == "php") {
        std::ranges::replace(spec, '\\', '/');
    }
    if (text.language == "lua") {
        std::ranges::replace(spec, '.', '/');
    }
    const auto* found = ending_in(spec);
    if (found == nullptr) {
        return Fit::none;
    }
    what = found->file;
    if (style == ImportStyle::include) {
        if (text.angled && analysis::resolve::of_the_system(spec)) {
            return Fit::none;
        }
        return text.angled && spec.find('/') == std::string::npos ? Fit::may : Fit::does;
    }
    return spec.find('/') == std::string::npos ? Fit::may : Fit::does;
}

MovedNames::Fit MovedNames::fit(const ImportText& text, ImportStyle style, const Lead& was,
                                std::string& what) const {
    if (style == ImportStyle::python) {
        return python(text, was, what);
    }
    if (!was.files.empty()) {
        return Fit::none;
    }
    const auto scheme = text.spec.find(':'); // `node:fs`, `sass:math`, `https://`
    if (scheme != std::string_view::npos) {
        return Fit::none;
    }
    return style == ImportStyle::script ? script(path_in(text.spec, style), text.importer, what)
                                        : path(text, style, what);
}

} // namespace ulsp::edit::detail
