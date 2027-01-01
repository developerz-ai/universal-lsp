// How a moved ECMAScript module is said: relative stays relative and an alias an alias, with an
// extension where there was one. What tsconfig.json and package.json map is read backwards here,
// and forwards by the resolver when the plan checks the result.
#include "edit/move_spelling.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace ulsp::edit::detail {
namespace {

using analysis::resolve::ImportRules;
using analysis::resolve::PackageJson;
using analysis::resolve::PackageValue;
using analysis::resolve::ProjectConfig;

/// Of the files a module path may name without its extension, or by that of what is built from it.
/// The longest first.
constexpr std::array<std::string_view, 11> kExtensions{
    ".d.mts", ".d.cts", ".d.ts", ".tsx", ".mts", ".cts", ".jsx", ".mjs", ".cjs", ".ts", ".js"};

std::string_view extension_of(std::string_view name) {
    const auto at = std::ranges::find_if(kExtensions, [&](std::string_view each) {
        return name.size() > each.size() && name.ends_with(each);
    });
    return at == kExtensions.end() ? std::string_view{} : *at;
}

std::string_view without(std::string_view path, std::string_view extension) {
    return path.substr(0, path.size() - extension.size());
}

/// What a compiler makes of a file with `extension`: `./till.js` is how `till.ts` is imported.
std::string_view built(std::string_view extension) {
    if (extension.ends_with(".mts")) {
        return ".mjs";
    }
    if (extension.ends_with(".cts")) {
        return ".cjs";
    }
    return extension.ends_with("ts") || extension == ".tsx" ? ".js" : extension;
}

/// Found where no extension is written.
bool implied(std::string_view extension) {
    return extension == ".ts" || extension == ".tsx" || extension == ".d.ts" ||
           extension == ".js" || extension == ".jsx";
}

/// How the path of a file is said, the way that `spec` said `target` first. Without a root.
std::vector<std::string> bodies(std::string_view spec, std::string_view target,
                                std::string_view now) {
    const auto name = name_of(spec);
    const auto extension = extension_of(name_of(now));
    if (extension.empty()) {
        constexpr std::string_view json = ".json";      // which Node's `require` finds without it
        std::vector<std::string> out{std::string(now)}; // `App.vue`, `theme.css`
        if (now.ends_with(json) && target.ends_with(json) &&
            name.find('.') == std::string_view::npos) {
            out.insert(out.begin(), std::string(without(now, json)));
        }
        return out;
    }
    const auto stem = without(now, extension);
    const auto said = extension_of(name);
    std::string run(stem);
    run += said == ".jsx" && extension == ".tsx" ? said : built(extension);
    std::vector<std::string> bare;
    if (name_of(stem) == "index") {
        bare = {std::string(directory_of(stem)), std::string(stem)};
        if (name == "index") {
            std::ranges::reverse(bare);
        }
    } else {
        bare = {std::string(stem)};
    }
    std::vector<std::string> out;
    const auto add_bare = [&] { out.insert(out.end(), bare.begin(), bare.end()); };
    if (name == name_of(target) && !said.empty()) {
        out = {std::string(now), run};
    } else if (!said.empty()) {
        out = {run, std::string(now)};
    } else if (implied(extension) || extension == extension_of(name_of(target))) {
        add_bare();
        return out;
    } else { // `./till` for till.mts: an extension has to be written now
        return {run, std::string(now)};
    }
    return out;
}

/// The part of `path` that the `*` of `pattern` stands for; nullopt: another path.
std::optional<std::string_view> starred(std::string_view pattern, std::string_view path) {
    const auto star = pattern.find('*');
    if (star == std::string_view::npos) {
        return pattern == path ? std::optional(std::string_view{}) : std::nullopt;
    }
    const auto head = pattern.substr(0, star);
    const auto tail = pattern.substr(star + 1);
    if (path.size() < head.size() + tail.size() || !path.starts_with(head) ||
        !path.ends_with(tail)) {
        return std::nullopt;
    }
    return path.substr(head.size(), path.size() - head.size() - tail.size());
}

std::string fill(std::string_view pattern, std::string_view with) {
    const auto star = pattern.find('*');
    return star == std::string_view::npos
               ? std::string(pattern)
               : std::string(pattern.substr(0, star)) + std::string(with) +
                     std::string(pattern.substr(star + 1));
}

void add(std::vector<std::string>& out, std::string spec) {
    if (!spec.empty() && std::ranges::find(out, spec) == out.end()) {
        out.push_back(std::move(spec));
    }
}

void add_relative(std::string_view importer, const std::vector<std::string>& said,
                  std::vector<std::string>& out) {
    for (const auto& body : said) {
        const auto path = relative_to(directory_of(importer), body);
        add(out, path.empty() ? "." : path == ".." || path.starts_with("../") ? path : "./" + path);
    }
}

/// By `paths` of the tsconfig: the name `spec` was said by first, then the closest.
void add_aliases(const ImportRules& project, std::string_view spec,
                 const std::vector<std::string>& said, std::vector<std::string>& out) {
    std::vector<analysis::resolve::PathMapping> names(project.paths.begin(), project.paths.end());
    std::ranges::stable_sort(names, [&](const auto& a, const auto& b) {
        const auto rank = [&](const auto& name) {
            return std::pair(!starred(name.first, spec), name.first.size());
        };
        const auto [other, length] = rank(a);
        const auto [other_b, length_b] = rank(b);
        return other != other_b ? !other : length > length_b;
    });
    for (const auto& [name, targets] : names) {
        for (const auto& body : said) {
            for (const auto& target : targets) {
                const auto place = project.place(target);
                if (const auto part = place ? starred(*place, body) : std::nullopt) {
                    add(out, fill(name, *part));
                }
            }
        }
    }
}

/// `src/till` for `dist/till.js`, which is built from it: what the resolver reads such a target as.
std::string source_of(std::string_view target, std::string_view package) {
    auto path = std::string(without(target, extension_of(target)));
    const auto below = package.empty() ? 0 : package.size() + 1;
    for (const std::string_view top : {"dist/", "build/", "lib/", "out/", "esm/", "cjs/"}) {
        if (path.size() > below && std::string_view(path).substr(below).starts_with(top)) {
            return path.replace(below, top.size(), "src/");
        }
    }
    return path;
}

/// Whether `called`, a name of the package's `exports` or `imports`, stands for nothing: of those
/// that match it the most specific one is `null`, whatever a wider one says.
bool is_closed(const PackageJson& package, std::string_view called) {
    using Rank = std::pair<std::size_t, std::size_t>; // the text before the `*`, then all of it
    const auto best = [&](const auto& names, const auto& name_of_one) {
        std::optional<Rank> out;
        for (const auto& each : names) {
            const std::string& name = name_of_one(each);
            if (starred(name, called)) {
                out = std::max(out, std::optional(Rank{name.find('*'), name.size()}));
            }
        }
        return out;
    };
    const auto closed =
        best(package.closed, [](const std::string& name) -> const std::string& { return name; });
    return closed &&
           closed > best(called.starts_with('#') ? package.imports : package.exports,
                         [](const auto& each) -> const std::string& { return each.name; });
}

/// Whether a path in this file has its ending written, as Node asks for one: by the tsconfig, by
/// the kind of module it is, or as its neighbours do.
bool writes_endings(const StaleImport& import, const ProjectConfig& config) {
    const auto* package = config.package_around(import.importer);
    if (config.takes_whole_paths(import.importer) || import.importer.ends_with(".mjs") ||
        import.importer.ends_with(".mts") ||
        (import.importer.ends_with(".js") && package != nullptr && package->modules)) {
        return true;
    }
    const auto* facts = import.was.facts;
    return facts != nullptr && std::ranges::any_of(facts->imports.spec, [&](const auto& ref) {
               const auto spec = facts->str(ref);
               return spec.starts_with('.') &&
                      !extension_of(name_of(spec.substr(0, spec.find('?')))).empty();
           });
}

/// What the `*` of `target`, where a name of the package in `dir` leads, is for the file at `now`
/// or what is built from it. Behind a `*` with an ending, `./dist/*.d.ts`, the file has none more.
/// One without is Node's whole path, and to a bundler one that it may add an ending to.
std::vector<std::string> stars(std::string_view target, std::string_view dir,
                               std::string_view now) {
    const auto extension = extension_of(now);
    const auto stem = without(now, extension);
    const auto bare = without(target, extension_of(target));
    const auto source = source_of(target, dir);
    std::vector<std::string> out;
    const auto take = [&](std::string_view pattern, std::string_view path) {
        if (const auto part = starred(pattern, path);
            part && std::ranges::find(out, *part) == out.end()) {
            out.emplace_back(*part);
        }
    };
    take(target, now);
    if (bare.size() == target.size()) {
        take(source, std::string(stem) + std::string(built(extension)));
    }
    take(bare, stem);
    take(source, stem);
    return out;
}

/// By a name of `exports`, or of `imports`, of the package: first those with an ending, or without
/// one, as `spec` is.
void add_named(const std::vector<analysis::resolve::PackageName>& names, const PackageJson& package,
               std::string_view prefix, std::string_view spec, std::string_view now,
               std::vector<std::string>& out) {
    std::vector<std::string> found;
    for (const auto& name : names) {
        for (const auto& value : name.values) {
            if (value.kind != PackageValue::Kind::file || value.path.empty()) {
                continue;
            }
            for (const auto& star : stars(value.path, package.dir, now)) {
                const auto called = fill(name.name, star);
                if (!is_closed(package, called)) {
                    add(found, prefix.empty() ? called // `#till`
                               : called == "."
                                   ? std::string(prefix)
                                   : std::string(prefix) + called.substr(1)); // `./till`
                }
            }
        }
    }
    const auto ended = [](std::string_view path) { return !extension_of(name_of(path)).empty(); };
    std::ranges::stable_partition(
        found, [&](const std::string& each) { return ended(each) == ended(spec); });
    for (auto& each : found) {
        add(out, std::move(each));
    }
}

/// `@acme/till` of `@acme/till/open`.
std::string_view package_of(std::string_view spec) {
    auto slash = spec.find('/');
    if (spec.starts_with('@') && slash != std::string_view::npos) {
        slash = spec.find('/', slash + 1);
    }
    return spec.substr(0, slash);
}

} // namespace

bool script_names(std::string_view spec, std::string_view target) {
    const auto name = name_of(spec);
    const auto file = name_of(target);
    if (name == file) {
        return true;
    }
    const auto extension = extension_of(file);
    const auto stem = without(file, extension);
    if (const auto said = extension_of(name); !said.empty()) {
        return without(name, said) == stem &&
               (built(extension) == said || (said == ".jsx" && extension == ".tsx"));
    }
    if (extension.empty()) {
        return false;
    }
    if (name.empty() || name == "." || name == "..") {
        return stem == "index";
    }
    return stem == name || (stem == "index" && name_of(directory_of(target)) == name);
}

std::vector<std::string> script_spellings(const StaleImport& import, const Layouts& layouts) {
    const auto spec = import.was.spec;
    const auto said = bodies(spec, import.target, import.now);
    std::vector<std::string> out;
    if (spec.starts_with('.')) {
        add_relative(import.importer, said, out);
        return out;
    }
    const auto& config = layouts.project_after;
    const auto project = config.import_rules_for(import.importer);
    if (spec.starts_with('#')) {
        if (const auto* own = config.package_around(import.importer)) {
            add_named(own->imports, *own, {}, spec, import.now, out);
        }
    }
    add_aliases(project, spec, said, out);
    if (project.base_url) {
        const std::string base(*project.base_url);
        const auto below = base.empty() ? 0 : base.size() + 1;
        for (const auto& body : said) {
            if (below == 0 || body.starts_with(base + "/")) {
                add(out, body.substr(below));
            }
        }
    }
    const auto* package = spec.starts_with('#') ? nullptr : config.package_named(package_of(spec));
    if (package != nullptr) {
        add_named(package->exports, *package, package->name, spec, import.now, out);
        const auto below = package->dir.empty() ? 0 : package->dir.size() + 1;
        const bool open = package->exports.empty() &&
                          std::ranges::none_of(package->closed, [](const std::string& name) {
                              return name.starts_with('.');
                          });
        for (const auto& body : said) { // what has `exports` gives nothing else
            if (open && (below == 0 || body.starts_with(package->dir + "/"))) {
                add(out, package->name + "/" + body.substr(below));
            }
        }
        // Another package has no path of its own into this one.
        if (config.package_around(import.importer) != package) {
            return out;
        }
    }
    if (!writes_endings(import, config)) {
        add_relative(import.importer, said, out);
        return out;
    }
    // What a name stood for without an ending has one as a path: that of the file itself in a file
    // that nothing is built from.
    auto whole = bodies("./_.js", import.target, import.now);
    if (import.importer.ends_with(".js") || import.importer.ends_with(".mjs")) {
        std::ranges::stable_partition(whole,
                                      [&](const std::string& body) { return body == import.now; });
    }
    add_relative(import.importer, whole, out);
    return out;
}

} // namespace ulsp::edit::detail

namespace ulsp::edit {

std::string declarations_of(std::string_view path) {
    if (path.ends_with(".py")) {
        return std::string(path) + "i";
    }
    const auto extension = detail::extension_of(detail::name_of(path));
    const auto declared = extension == ".js" || extension == ".jsx" ? ".d.ts"
                          : extension == ".mjs"                     ? ".d.mts"
                          : extension == ".cjs"                     ? ".d.cts"
                                                                    : std::string_view{};
    return declared.empty() ? std::string{}
                            : std::string(detail::without(path, extension)) + std::string(declared);
}

} // namespace ulsp::edit
