// Rust's `use` and `mod`: the crate's module tree, and which path of
// `use a::{b, c::{D, E as F}}` a name comes from.
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>
#include <optional>

namespace ulsp::analysis::resolve::detail {
namespace {

// The directory holding a crate's lib.rs / main.rs above `file`.
std::optional<std::string> crate_root(const FileSet& files, std::string_view file) {
    std::string_view dir = paths::dirname(file);
    while (true) {
        for (const std::string_view root : {"lib.rs", "main.rs"}) {
            if (files.contains(dir.empty() ? std::string(root)
                                           : std::string(dir) + "/" + std::string(root))) {
                return std::string(dir);
            }
        }
        if (dir.empty()) {
            return std::nullopt;
        }
        dir = paths::dirname(dir);
    }
}

// Where a module's children live: src/a.rs and src/a/mod.rs -> "src/a";
// src/lib.rs -> "src".
std::string module_dir(std::string_view file) {
    const auto base = paths::basename(file);
    if (base == "mod.rs" || base == "lib.rs" || base == "main.rs") {
        return std::string(paths::dirname(file));
    }
    return std::string(paths::without_extension(file));
}

// The file defining the module whose children live in `dir`.
std::optional<std::string> module_file(const FileSet& files, std::string_view dir,
                                       std::string_view crate_dir) {
    const std::string d(dir);
    if (dir == crate_dir) {
        for (const std::string_view root : {"lib.rs", "main.rs"}) {
            auto p = d.empty() ? std::string(root) : d + "/" + std::string(root);
            if (files.contains(p)) {
                return p;
            }
        }
    }
    if (files.contains(d + ".rs")) {
        return d + ".rs";
    }
    if (files.contains(d + "/mod.rs")) {
        return d + "/mod.rs";
    }
    return std::nullopt;
}

std::vector<std::string_view> split(std::string_view s, std::string_view sep) {
    std::vector<std::string_view> out;
    while (true) {
        const auto at = s.find(sep);
        out.push_back(s.substr(0, at));
        if (at == std::string_view::npos) {
            return out;
        }
        s.remove_prefix(at + sep.size());
    }
}

ImportResolution resolve_path(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    std::string_view spec = r.spec;
    if (const auto as = spec.find(" as "); as != std::string_view::npos) {
        spec = spec.substr(0, as);
        out.original = std::string(split(spec, "::").back());
    }
    if (spec.ends_with("::*")) {
        out.wildcard = true;
        spec.remove_suffix(3);
    }
    const auto crate = crate_root(files, r.importer);
    if (!crate) {
        out.external = true;
        return out;
    }
    auto segs = split(spec, "::");
    std::string dir;
    std::size_t i = 0;
    std::uint32_t inline_left = r.inline_modules;
    if (segs[0] == "crate") {
        dir = *crate;
        i = 1;
    } else if (segs[0] == "self" || segs[0] == "super") {
        dir = module_dir(r.importer);
        for (; i < segs.size() && (segs[i] == "self" || segs[i] == "super"); ++i) {
            if (segs[i] == "super") {
                if (inline_left > 0) {
                    --inline_left; // leaving an inline `mod { }` stays in this file
                } else {
                    dir = std::string(paths::dirname(dir));
                }
            }
        }
    } else if (const auto here = module_dir(r.importer);
               inline_left == 0 &&
               module_file(files, (here.empty() ? "" : here + "/") + std::string(segs[0]),
                           *crate)) {
        dir = here; // a child of this module: `mod args; pub use args::*;`
    } else if (module_file(files, (crate->empty() ? "" : *crate + "/") + std::string(segs[0]),
                           *crate)) {
        dir = *crate; // 2015-style crate-relative path
    } else {
        out.external = true;
        return out;
    }
    auto file = module_file(files, dir, *crate);
    for (; i < segs.size(); ++i) {
        const auto child = (dir.empty() ? "" : dir + "/") + std::string(segs[i]);
        const auto f = module_file(files, child, *crate);
        if (!f) {
            break; // the rest names items inside `file`
        }
        dir = child;
        file = f;
    }
    if (file) {
        add_if(files, *file, out.targets);
    }
    return out;
}

/// One path of a `use`, as a `use` of its own spells it, and what it binds
/// (empty: `*`).
struct Use {
    std::string spec;
    std::string bound;
};

/// `text` without its comments and line breaks.
std::string one_line(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto rest = text.substr(i);
        if (rest.starts_with("//")) {
            i += std::min(rest.find('\n'), rest.size());
        } else if (rest.starts_with("/*")) {
            i += std::min(rest.find("*/"), rest.size() - 2) + 1;
        } else {
            const bool space = text[i] == '\n' || text[i] == '\t' || text[i] == '\r';
            out += space ? ' ' : text[i];
        }
    }
    return out;
}

std::string_view trimmed(std::string_view text) {
    const auto from = std::min(text.find_first_not_of(' '), text.size());
    const auto to = text.find_last_not_of(' ');
    return text.substr(from, to == std::string_view::npos ? 0 : to + 1 - from);
}

void paths_of(std::string_view prefix, std::string_view tree, std::vector<Use>& out, int depth) {
    constexpr int max_depth = 16; // nobody nests braces like this
    tree = trimmed(tree);
    if (tree.empty() || depth > max_depth) {
        return;
    }
    const auto joined = [&](std::string_view path) {
        return prefix.empty() ? std::string(path) : std::string(prefix) + "::" + std::string(path);
    };
    if (const auto open = tree.find('{'); open != std::string_view::npos) {
        const auto close = tree.rfind('}');
        auto head = trimmed(tree.substr(0, open));
        if (head.ends_with("::")) {
            head.remove_suffix(2);
        }
        const auto around = head.empty() ? std::string(prefix) : joined(head);
        auto list =
            tree.substr(open + 1, close == std::string_view::npos ? close : close - open - 1);
        int braces = 0;
        std::size_t from = 0;
        for (std::size_t i = 0; i <= list.size(); ++i) {
            if (i == list.size() || (list[i] == ',' && braces == 0)) {
                paths_of(around, list.substr(from, i - from), out, depth + 1);
                from = i + 1;
            } else {
                braces += list[i] == '{' ? 1 : list[i] == '}' ? -1 : 0;
            }
        }
        return;
    }
    const auto as = tree.find(" as ");
    const auto path = trimmed(tree.substr(0, as));
    auto whole = path == "self" ? std::string(prefix) : joined(path);
    auto bound = as == std::string_view::npos ? std::string(split(whole, "::").back())
                                              : std::string(trimmed(tree.substr(as + 4)));
    if (as != std::string_view::npos) {
        whole += " as " + bound;
    }
    out.push_back({std::move(whole), bound == "*" ? std::string{} : std::move(bound)});
}

} // namespace

ImportResolution resolve_rust(const ImportRequest& r, const FileSet& files) {
    if (r.spec.find('{') == std::string_view::npos) {
        return resolve_path(r, files);
    }
    std::vector<Use> uses;
    paths_of({}, one_line(r.spec), uses, 0);
    ImportResolution out;
    out.external = true;
    for (const auto& use : uses) {
        auto one = r;
        one.spec = use.spec;
        const auto found = resolve_path(one, files);
        out.external = out.external && found.external;
        for (const auto target : found.targets) {
            if (std::ranges::find(out.targets, target) == out.targets.end()) {
                out.targets.push_back(target);
            }
        }
    }
    return out;
}

std::uint32_t inline_modules(const extract::FileFacts& facts, std::uint32_t import) {
    std::uint32_t out = 0;
    const auto inner = facts.imports.range[import].bytes;
    for (std::uint32_t d = 0; facts.language == "rust" && d < facts.defs.size(); ++d) {
        const auto outer = facts.defs.range[d].bytes;
        out += facts.defs.kind[d] == extract::DefKind::module && outer.begin <= inner.begin &&
               inner.end <= outer.end;
    }
    return out;
}

std::optional<ImportResolution> braced_use(const extract::FileFacts& facts, std::uint32_t import,
                                           std::string_view bound, std::string_view importer,
                                           const FileSet& files) {
    const auto spec = facts.str(facts.imports.spec[import]);
    if (facts.language != "rust" || spec.find('{') == std::string_view::npos) {
        return std::nullopt;
    }
    std::vector<Use> uses;
    paths_of({}, one_line(spec), uses, 0);
    const auto use = std::ranges::find(uses, bound, &Use::bound);
    if (use == uses.end()) {
        return std::nullopt;
    }
    return resolve_path({.language = facts.language,
                         .importer = importer,
                         .spec = use->spec,
                         .bound = {},
                         .inline_modules = inline_modules(facts, import)},
                        files);
}

} // namespace ulsp::analysis::resolve::detail

namespace ulsp::analysis::resolve {

const ImportResolution& Lookup::import_of(std::uint32_t row, std::string_view bound,
                                          ImportResolution& held) const {
    auto own = detail::braced_use(self_.surface(), row, bound, ws_.files.path(file_), ws_.files);
    if (!own) {
        return self_.imports[row];
    }
    held = std::move(*own);
    return held;
}

} // namespace ulsp::analysis::resolve
