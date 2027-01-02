// The names by which an import waits for files that come or go, and by which such a file is waited
// for. An import has those that it spells, and those of the files that its language, or a build
// file of the project, says for it.
#include "analysis/resolve/js_modules.hpp"
#include "imports.hpp"
#include "paths.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// What ends a stem in a spec, whatever the language: `a/b`, `a.b`, `a::{b, c}`, `A\B`.
constexpr std::string_view kBetweenStems = "/.:{}, \\";

/// The stems of the files that a module of JavaScript was looked for in, where its `spec` does not
/// spell them: the first of them that comes or goes changes what it means. Not those of a package's
/// other names, of which it may have thousands. A path spells them but where its directory has a
/// package.json, which may name any file.
std::vector<std::string> looked_for(std::string_view importer, std::string_view spec,
                                    const Workspace& ws) {
    if (spec.starts_with('.')) {
        const auto directory = paths::join(paths::dirname(importer), spec);
        const auto* package =
            directory ? ws.config.package_around(*directory + "/package.json") : nullptr;
        if (package == nullptr || package->dir != *directory) {
            return {};
        }
    }
    const auto spelled = import_stems(spec);
    std::set<std::string, std::less<>> stems(spelled.begin(), spelled.end());
    const auto lookup = [&](std::string_view path) {
        // One of the names that file_stems() has for a file is enough.
        const auto first = first_stem(path);
        if (!stems.contains(first) && !stems.contains(first_stem(paths::dirname(path)))) {
            stems.emplace(first);
        }
        return ws.files.find(path);
    };
    static_cast<void>(js_module(importer, spec, lookup, &ws.config));
    return {stems.begin(), stems.end()};
}

} // namespace

std::vector<std::string> entry_stems(std::string_view language, std::string_view importer,
                                     std::string_view spec, const Workspace& ws) {
    if (language == "rust") {
        return {"lib", "main"};
    }
    if (language == "go") {
        const auto dir = ws.go.package_dir(importer, spec);
        return dir ? std::vector{std::string(paths::basename(*dir))} : std::vector<std::string>{};
    }
    if (language == "typescript" || language == "tsx" || language == "javascript") {
        return looked_for(importer, spec, ws);
    }
    return {};
}

std::vector<std::string> import_stems(std::string_view spec) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const auto s = paths::without_extension(cur);
        if (!s.empty() && std::ranges::find(out, s) == out.end()) {
            out.emplace_back(s);
        }
        cur.clear();
    };
    for (const char c : spec) {
        if (kBetweenStems.find(c) != std::string_view::npos) {
            flush();
        } else {
            cur += c;
        }
    }
    flush();
    if (out.empty()) {
        out.emplace_back(); // "." / "..": re-resolved whenever any file comes or goes
    }
    return out;
}

std::string_view first_stem(std::string_view path) {
    const auto name = paths::basename(path);
    const auto begin = std::min(name.find_first_not_of(kBetweenStems), name.size());
    return name.substr(begin, name.find_first_of(kBetweenStems, begin) - begin);
}

std::vector<std::string_view> file_stems(std::string_view path, const FileSet& files) {
    std::vector<std::string_view> out{paths::stem(path), {}};
    const auto add = [&](std::string_view name) {
        if (std::ranges::find(out, name) == out.end()) {
            out.push_back(name);
        }
    };
    add(first_stem(path));
    const auto dir = paths::dirname(path);
    add(paths::basename(dir));
    add(first_stem(dir));
    std::ranges::copy(swift_modules(path, files), std::back_inserter(out));
    return out;
}

} // namespace ulsp::analysis::resolve
