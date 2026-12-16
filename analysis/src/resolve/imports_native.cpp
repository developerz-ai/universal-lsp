// Import rules for the module systems that need build-file data or a module
// tree: TS/JS (tsconfig, package.json), Rust (crate/mod tree), Go (go.mod),
// Java/Kotlin (package directories), C/C++ (include paths).
#include "analysis/index/symbol_table.hpp"
#include "analysis/resolve/js_modules.hpp"
#include "imports.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace ulsp::analysis::resolve::detail {

void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out) {
    if (const auto id = files.find(path); id && std::ranges::find(out, *id) == out.end()) {
        out.push_back(*id);
    }
}

namespace {

// ---- TS / JS -------------------------------------------------------------

constexpr std::array kJsExtensions{
    std::string_view{".ts"},  std::string_view{".tsx"}, std::string_view{".d.ts"},
    std::string_view{".js"},  std::string_view{".jsx"}, std::string_view{".mjs"},
    std::string_view{".cjs"},
};

// The file a module path names: as is, with an extension, as a directory
// index; TS ESM's `./x.js` that is really `./x.ts` included.
std::optional<FileId> first_js_file(std::string_view base, const ModuleFileLookup& lookup,
                                    bool typed) {
    const auto ext = paths::extension(base);
    const bool runtime = ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs";
    const std::string stripped(runtime ? paths::without_extension(base) : base);
    if (typed && runtime) {
        const auto candidates = ext == ".mjs"   ? std::array{".mts", ".d.mts", ""}
                                : ext == ".cjs" ? std::array{".cts", ".d.cts", ""}
                                                : std::array{".ts", ".tsx", ".d.ts"};
        for (const auto* e : candidates) {
            if (*e != '\0') {
                if (const auto found = lookup(stripped + e)) {
                    return found;
                }
            }
        }
    }
    if (!ext.empty()) {
        if (const auto found = lookup(base)) {
            return found;
        }
    }
    for (const auto e : kJsExtensions) {
        if (const auto found = lookup(stripped + std::string(e))) {
            return found;
        }
    }
    const auto index = stripped.empty() ? std::string("index") : stripped + "/index";
    for (const auto e : kJsExtensions) {
        if (const auto found = lookup(index + std::string(e))) {
            return found;
        }
    }
    return std::nullopt;
}

// A package.json target in the package's build output (`dist/index.js`,
// `lib/x.d.ts`), which a source checkout rarely holds: the source file it
// was built from, by the universal convention (`src/index.ts`, `src/x.ts`).
// Nothing when the target exists or no source file mirrors it.
std::optional<FileId> package_file(const ModuleFileLookup& lookup, std::string_view pkg_dir,
                                   std::string_view target, bool typed) {
    const auto out = first_js_file(target, lookup, typed);
    if (out) {
        return out;
    }
    std::string_view rel = target;
    if (!pkg_dir.empty()) {
        if (!rel.starts_with(pkg_dir) || rel.size() == pkg_dir.size() ||
            rel[pkg_dir.size()] != '/') {
            return out;
        }
        rel.remove_prefix(pkg_dir.size() + 1);
    }
    const auto slash = rel.find('/');
    const auto top = rel.substr(0, slash);
    if (slash == std::string_view::npos || (top != "dist" && top != "build" && top != "lib" &&
                                            top != "out" && top != "esm" && top != "cjs")) {
        return out;
    }
    std::string source = (pkg_dir.empty() ? "" : std::string(pkg_dir) + "/") + "src/" +
                         std::string(rel.substr(slash + 1));
    if (source.ends_with(".d.ts")) {
        source.resize(source.size() - 5);
    }
    return first_js_file(source, lookup, typed);
}

// `@scope/pkg/sub` -> ("@scope/pkg", "./sub"); `pkg` -> ("pkg", ".").
std::pair<std::string_view, std::string> split_package(std::string_view spec) {
    auto slash = spec.find('/');
    if (spec.starts_with('@') && slash != std::string_view::npos) {
        slash = spec.find('/', slash + 1);
    }
    if (slash == std::string_view::npos) {
        return {spec, "."};
    }
    return {spec.substr(0, slash), "./" + std::string(spec.substr(slash + 1))};
}

// `pattern` with at most one `*`: the text the star matched, or nullopt.
std::optional<std::string_view> star_match(std::string_view pattern, std::string_view text) {
    const auto star = pattern.find('*');
    if (star == std::string_view::npos) {
        return pattern == text ? std::optional<std::string_view>{std::string_view{}} : std::nullopt;
    }
    const auto prefix = pattern.substr(0, star);
    const auto suffix = pattern.substr(star + 1);
    if (text.size() < prefix.size() + suffix.size() || !text.starts_with(prefix) ||
        !text.ends_with(suffix)) {
        return std::nullopt;
    }
    return text.substr(prefix.size(), text.size() - prefix.size() - suffix.size());
}

std::string replace_star(std::string_view target, std::string_view with) {
    std::string out(target);
    if (const auto star = out.find('*'); star != std::string::npos) {
        out.replace(star, 1, with);
    }
    return out;
}

// ---- Rust ----------------------------------------------------------------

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

} // namespace

} // namespace ulsp::analysis::resolve::detail

namespace ulsp::analysis::resolve {

JsModule js_module(std::string_view importer, std::string_view spec, const ModuleFileLookup& lookup,
                   const ProjectConfig* config) {
    const auto ext = paths::extension(importer);
    const bool typed = ext == ".ts" || ext == ".tsx" || ext == ".mts" || ext == ".cts";
    const auto js_file = [&](std::string_view base) {
        return detail::first_js_file(base, lookup, typed);
    };
    if (spec.starts_with('.')) {
        if (const auto base = paths::join(paths::dirname(importer), spec)) {
            return {.file = js_file(*base)};
        }
        return {.file = {}};
    }
    if (config == nullptr) {
        return {.file = {}, .external = true};
    }
    const auto ts = config->tsconfig_for(importer);
    auto best = ts.paths.end();
    std::string_view captured;
    for (auto it = ts.paths.begin(); it != ts.paths.end(); ++it) {
        const auto& pattern = it->first;
        if (const auto star = detail::star_match(pattern, spec)) {
            const auto prefix = pattern.find('*');
            if (best == ts.paths.end() || prefix == std::string::npos ||
                (best->first.find('*') != std::string::npos && prefix > best->first.find('*'))) {
                best = it;
                captured = *star;
            }
        }
    }
    if (best != ts.paths.end()) {
        for (const auto& target : best->second) {
            if (const auto file = js_file(detail::replace_star(target, captured))) {
                return {.file = file};
            }
        }
    }
    if (ts.has_base_url) {
        if (const auto base = paths::join(ts.base_url, spec)) {
            if (const auto file = js_file(*base)) {
                return {.file = file};
            }
        }
    }
    const auto [name, sub] = detail::split_package(spec);
    if (const auto* pkg = config->package_named(name)) {
        for (const auto& [subpath, target] : pkg->exports) {
            if (const auto star = detail::star_match(subpath, sub)) {
                if (const auto file = detail::package_file(
                        lookup, pkg->dir, detail::replace_star(target, *star), typed)) {
                    return {.file = file};
                }
            }
        }
        if (sub == "." && !pkg->main.empty()) {
            if (const auto file = detail::package_file(lookup, pkg->dir, pkg->main, typed)) {
                return {.file = file};
            }
        }
        if (const auto base = paths::join(pkg->dir, sub)) {
            if (const auto file = js_file(*base)) {
                return {.file = file};
            }
        }
        if (sub == ".") {
            return {.file = js_file(pkg->dir.empty() ? "src" : pkg->dir + "/src")};
        }
        return {.file = {}};
    }
    return {.file = {}, .external = true};
}

std::vector<std::string> entry_stems(std::string_view language, std::string_view importer,
                                     std::string_view spec, const ProjectConfig& config) {
    if (language == "rust") {
        return {"lib", "main"};
    }
    if (language == "go") {
        const auto [module, dir] = config.go_module_for(importer);
        return spec == module ? std::vector{std::string(paths::basename(dir))}
                              : std::vector<std::string>{};
    }
    std::vector<std::string> out;
    const bool js = language == "typescript" || language == "tsx" || language == "javascript";
    const auto* pkg = js ? config.package_named(detail::split_package(spec).first) : nullptr;
    if (pkg != nullptr) {
        out.emplace_back("index");
        // `dist/client.d.ts`: up to the first dot, as its source is spelled.
        const auto declare = [&](std::string_view target) {
            const auto base = paths::basename(target);
            out.emplace_back(base.substr(0, base.find('.')));
        };
        declare(pkg->main);
        for (const auto& [subpath, target] : pkg->exports) {
            declare(target);
        }
        std::erase(out, "");
    }
    return out;
}

} // namespace ulsp::analysis::resolve

namespace ulsp::analysis::resolve::detail {

ImportResolution resolve_js(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config) {
    const auto module = js_module(
        r.importer, r.spec, [&](std::string_view path) { return files.find(path); }, &config);
    ImportResolution out;
    out.external = module.external;
    if (module.file) {
        out.targets.push_back(*module.file);
    }
    return out;
}

ImportResolution resolve_rust(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    std::string_view spec = r.spec;
    if (const auto as = spec.find(" as "); as != std::string_view::npos) {
        spec = spec.substr(0, as);
        out.original = std::string(split(spec, "::").back());
    }
    if (const auto group = spec.find("::{"); group != std::string_view::npos) {
        spec = spec.substr(0, group);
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

ImportResolution resolve_go(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config) {
    ImportResolution out;
    out.implicit_binding = std::string(paths::basename(r.spec));
    const auto [module, mod_dir] = config.go_module_for(r.importer);
    std::optional<std::string> dir;
    if (!module.empty() && r.spec == module) {
        dir = std::string(mod_dir);
    } else if (!module.empty() && r.spec.starts_with(module) && r.spec.size() > module.size() &&
               r.spec[module.size()] == '/') {
        dir = paths::join(mod_dir, r.spec.substr(module.size() + 1));
    }
    if (!dir) {
        out.external = true;
        return out;
    }
    for (const auto id : files.in_dir(*dir)) {
        const auto p = files.path(id);
        if (paths::extension(p) == ".go" && !p.ends_with("_test.go")) {
            out.targets.push_back(id);
        }
    }
    return out;
}

namespace {

/// The one workspace header `spec` can mean when no include directory is
/// known (no compile_commands.json): `engine/core/error.hpp` for
/// `lib/include/engine/core/error.hpp`, or a bare quoted `lib.h` for
/// `lib/include/lib.h`. Two matches prove nothing, nor does one that may be the
/// system's: a bare `<lib.h>`, or a library vendored here and installed there.
std::optional<FileId> only_header_ending_in(std::string_view spec, bool angled,
                                            const FileSet& files) {
    const bool bare = spec.find('/') == std::string_view::npos;
    if (spec.starts_with('.') || (bare && (angled || spec.find('.') == std::string_view::npos))) {
        return std::nullopt;
    }
    const auto tail = (bare ? "/include/" : "/") + std::string(spec);
    std::optional<FileId> found;
    for (const auto id : files.by_basename(paths::basename(spec))) {
        if (files.path(id).ends_with(tail)) {
            const bool vendored =
                (index::path_flags(files.path(id)) & index::symbol_flags::vendored) != 0;
            if (found || (bare && vendored)) {
                return std::nullopt;
            }
            found = id;
        }
    }
    return found;
}

/// `sys/types.h`, `string.h`: headers the system has, so the compiler reads
/// those, whatever copy the workspace keeps.
bool system_header(std::string_view spec) {
    constexpr std::string_view files =
        " aio.h aliases.h alloca.h ar.h argp.h argz.h assert.h byteswap.h complex.h cpio.h "
        "ctype.h dirent.h dlfcn.h elf.h endian.h envz.h err.h errno.h error.h execinfo.h "
        "fcntl.h features.h fenv.h float.h fmtmsg.h fnmatch.h fstab.h fts.h ftw.h gconv.h "
        "getopt.h glob.h grp.h gshadow.h iconv.h ifaddrs.h inttypes.h io.h iso646.h "
        "langinfo.h lastlog.h libgen.h libintl.h limits.h link.h locale.h malloc.h math.h "
        "mcheck.h memory.h mntent.h monetary.h mqueue.h ndbm.h netdb.h nl_types.h nss.h "
        "obstack.h paths.h poll.h printf.h process.h pthread.h pty.h pwd.h regex.h "
        "regexp.h resolv.h sched.h search.h semaphore.h setjmp.h sgtty.h shadow.h "
        "signal.h spawn.h stab.h stdalign.h stdarg.h stdatomic.h stdbit.h stdbool.h "
        "stdckdint.h stddef.h stdint.h stdio.h stdio_ext.h stdlib.h stdnoreturn.h "
        "string.h strings.h syscall.h sysexits.h syslog.h tar.h termio.h termios.h "
        "tgmath.h thread_db.h threads.h time.h ttyent.h uchar.h ucontext.h ulimit.h "
        "unistd.h utime.h utmp.h utmpx.h values.h wait.h wchar.h wctype.h windows.h "
        "winsock2.h wordexp.h ";
    constexpr std::string_view dirs[]{"arpa",     "asm",  "asm-generic", "bits", "gnu",
                                      "linux",    "mach", "machine",     "net",  "netinet",
                                      "netinet6", "rpc",  "sys"};
    return files.find(" " + std::string(spec) + " ") != std::string_view::npos ||
           std::ranges::find(dirs, spec.substr(0, spec.find('/'))) != std::end(dirs);
}

} // namespace

ImportResolution resolve_c(const ImportRequest& r, const FileSet& files,
                           const ProjectConfig& config) {
    ImportResolution out;
    out.wildcard = true;
    // The quote form searches the includer's directory first; the angle form
    // skips it. Both search it here: a workspace header shadowing a system one
    // is the rarer case.
    if (const auto p = paths::join(paths::dirname(r.importer), r.spec)) {
        add_if(files, *p, out.targets);
    }
    if (out.targets.empty()) {
        for (const auto& dir : config.include_dirs_for(r.importer)) {
            if (const auto p = paths::join(dir, r.spec)) {
                add_if(files, *p, out.targets);
                if (!out.targets.empty()) {
                    break;
                }
            }
        }
    }
    if (out.targets.empty()) {
        for (const std::string_view dir : {"include", ""}) {
            if (const auto p = paths::join(dir, r.spec)) {
                add_if(files, *p, out.targets);
            }
        }
    }
    // With a compile command, what no directory of it holds is not indexed.
    if (out.targets.empty() && config.include_dirs_for(r.importer).empty() &&
        !system_header(r.spec)) {
        if (const auto only = only_header_ending_in(r.spec, r.angled, files)) {
            out.targets.push_back(*only);
        }
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
