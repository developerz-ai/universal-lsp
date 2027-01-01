// Import rules for the module systems that need build-file data or a module
// tree: TS/JS (tsconfig, package.json), Go (go_modules.hpp), C/C++ (include paths).
#include "analysis/index/vendored.hpp"
#include "analysis/resolve/js_modules.hpp"
#include "imports.hpp"
#include "paths.hpp"
#include "word_table.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <ranges>
#include <string_view>
#include <tuple>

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

/// The `index` of a directory.
std::optional<FileId> index_file(std::string_view directory, const ModuleFileLookup& lookup) {
    const auto index = directory.empty() ? std::string("index") : std::string(directory) + "/index";
    for (const auto e : kJsExtensions) {
        if (const auto found = lookup(index + std::string(e))) {
            return found;
        }
    }
    return std::nullopt;
}

/// `./a/`, `..` and `./` say a directory, whatever file is beside it.
bool says_directory(std::string_view spec) {
    const auto name = paths::basename(spec);
    return name.empty() || name == "." || name == "..";
}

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
    // Node's `require("./cfg")` finds cfg.json before a directory. A compiler wants the ending
    // written, so in its files that is what is left.
    const auto json = [&] { return runtime ? std::nullopt : lookup(std::string(base) + ".json"); };
    if (!typed) {
        if (const auto found = json()) {
            return found;
        }
    }
    if (const auto found = index_file(stripped, lookup)) {
        return found;
    }
    return typed ? json() : std::nullopt;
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
        if (std::ranges::find(kJsExtensions, paths::extension(source)) != kJsExtensions.end()) {
            return out; // `x.ts.d.ts`, which is what no x.ts becomes
        }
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

/// Every star: `./src/*/*.ts` names `./src/clock/clock.ts` for `clock`.
std::string replace_star(std::string_view target, std::string_view with) {
    std::string out;
    for (const char c : target) {
        if (c == '*') {
            out += with;
        } else {
            out += c;
        }
    }
    return out;
}

/// The file that others call `called` of `pkg`, by the most specific name that has one: under
/// conditions that are all `met`, or under others.
std::optional<FileId> exported_file(const ModuleFileLookup& lookup, const PackageJson& pkg,
                                    std::string_view called, const ImportRules& project, bool met,
                                    bool typed) {
    for (const auto& name : pkg.exports) {
        const auto matched = star_match(name.name, called);
        if (!matched) {
            continue;
        }
        const std::string_view star = *matched;
        for (const auto& [target, unmet] : choices(name, project.conditions)) {
            if ((unmet == 0) != met) {
                continue;
            }
            if (const auto file =
                    package_file(lookup, pkg.dir, replace_star(target->path, star), typed)) {
                return file;
            }
        }
    }
    return std::nullopt;
}

/// What the files of `pkg` call `called` (`#internal/clock`): the most specific name alone says,
/// and it may say another package.
JsModule internal_module(const ModuleFileLookup& lookup, const PackageJson& pkg,
                         std::string_view called, const ImportRules& project, bool typed) {
    for (const auto& name : pkg.imports) {
        const auto matched = star_match(name.name, called);
        if (!matched) {
            continue;
        }
        const std::string_view star = *matched;
        for (const auto& [target, unmet] : choices(name, project.conditions)) {
            if (target->external) {
                return {.file = {}, .external = true};
            }
            if (const auto file =
                    package_file(lookup, pkg.dir, replace_star(target->path, star), typed)) {
                return {.file = file};
            }
        }
        return {.file = {}}; // its file is not in this checkout
    }
    return {.file = {}, .external = true};
}

} // namespace

} // namespace ulsp::analysis::resolve::detail

namespace ulsp::analysis::resolve {

JsModule js_module(std::string_view importer, std::string_view spec, const ModuleFileLookup& lookup,
                   const ProjectConfig* config) {
    const auto ext = paths::extension(importer);
    const bool typed = ext == ".ts" || ext == ".tsx" || ext == ".mts" || ext == ".cts";
    const auto file_at = [&](std::string_view base, bool directory) {
        return directory
                   ? detail::index_file(base.substr(0, base.find_last_not_of('/') + 1), lookup)
                   : detail::first_js_file(base, lookup, typed);
    };
    const auto js_file = [&](std::string_view base) {
        return file_at(base, detail::says_directory(spec));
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
    const auto ts = config->import_rules_for(importer);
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
            const auto to = ts.place(target);
            if (!to) {
                continue;
            }
            // `"kit/": ["src/kit.ts"]`: what stands there says it, not the alias.
            const auto path = detail::replace_star(*to, captured);
            if (const auto file = file_at(path, detail::says_directory(path))) {
                return {.file = file};
            }
        }
    }
    if (ts.base_url) {
        if (const auto base = paths::join(*ts.base_url, spec)) {
            if (const auto file = js_file(*base)) {
                return {.file = file};
            }
        }
    }
    if (const auto* own = spec.starts_with('#') ? config->package_around(importer) : nullptr) {
        return detail::internal_module(lookup, *own, spec, ts, typed);
    }
    const auto package = detail::split_package(spec);
    const auto& sub = package.second;
    if (const auto* pkg = config->package_named(package.first)) {
        const auto exported = [&](bool met) {
            return detail::exported_file(lookup, *pkg, sub, ts, met, typed);
        };
        if (const auto file = exported(true)) {
            return {.file = file};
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
            if (const auto file = js_file(pkg->dir.empty() ? "src" : pkg->dir + "/src")) {
                return {.file = file};
            }
        }
        return {.file = exported(false)};
    }
    return {.file = {}, .external = true};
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

namespace {

/// The package a Go import path names: its last element, but a major version is the
/// module's (`example.com/shop/v2`), and so is gopkg.in's (`gopkg.in/yaml.v3`).
std::string_view go_package(std::string_view spec) {
    const auto version = [](std::string_view word) {
        return word.size() > 1 && word.front() == 'v' &&
               word.find_first_not_of("0123456789", 1) == std::string_view::npos;
    };
    const auto last = paths::basename(spec);
    if (const auto dot = last.rfind('.'); spec.starts_with("gopkg.in/") &&
                                          dot != std::string_view::npos &&
                                          version(last.substr(dot + 1))) {
        return last.substr(0, dot);
    }
    // No path writes a first version, so `api/v1` is a package called v1.
    if (last.size() < spec.size() && version(last) && last != "v0" && last != "v1") {
        return paths::basename(spec.substr(0, spec.size() - last.size() - 1));
    }
    return last;
}

} // namespace

ImportResolution resolve_go(const ImportRequest& r, Workspace& ws) {
    const auto& files = ws.files;
    ImportResolution out;
    out.implicit_binding = std::string(go_package(r.spec));
    // `import . "shop/store"` shows its names bare.
    out.wildcard = std::ranges::find(r.bound, ".") != r.bound.end();
    const auto dir = ws.go.package_dir(r.importer, r.spec);
    if (!dir) {
        out.external = true;
        return out;
    }
    for (const auto id : files.in_dir(*dir)) {
        ws.candidates_examined.step();
        const auto p = files.path(id);
        if (paths::extension(p) == ".go" && !p.ends_with("_test.go")) {
            out.targets.push_back(id);
        }
    }
    // The package clause names what is bound, not the directory (`package chi` of `.../v5`).
    // Of two, the first by path, whatever order the files came in; never a program's beside
    // them (a generator, `//go:build ignore`), which nobody imports.
    const auto package = [&](FileId id) -> std::string_view {
        return ws.records[id].surface().package;
    };
    auto named = out.targets | std::views::filter([&](FileId id) { return !package(id).empty(); });
    const auto first = std::ranges::min_element(
        named, {}, [&](FileId id) { return std::tuple{package(id) == "main", files.path(id)}; });
    if (first != named.end()) {
        out.implicit_binding = package(*first);
    }
    return out;
}

namespace {

/// The library a vendored file is of, by its directory: `deps/jemalloc` for
/// `deps/jemalloc/include/a/b.h`. Empty for the workspace's own code.
std::string_view library_around(std::string_view path) {
    const auto inside = index::vendored_directory(path);
    if (inside.empty()) {
        return {};
    }
    const auto below = inside.find('/', inside.find('/') + 1);
    return path.substr(0, static_cast<std::size_t>(inside.data() - path.data()) +
                              std::min(below, inside.size()));
}

/// The one workspace header `spec` can mean when no include directory is
/// known (no compile command): `engine/core/error.hpp` for
/// `lib/include/engine/core/error.hpp`, or a bare quoted `lib.h` for
/// `lib/include/lib.h`. Two matches prove nothing, nor does one that may be the
/// system's: a bare `<lib.h>`, or, outside of its own files, a library vendored here and
/// installed there.
std::optional<FileId> only_header_ending_in(std::string_view spec, bool angled,
                                            std::string_view importer, const FileSet& files) {
    const bool bare = spec.find('/') == std::string_view::npos;
    if (spec.starts_with('.') || (bare && (angled || spec.find('.') == std::string_view::npos))) {
        return std::nullopt;
    }
    const auto tail = (bare ? "/include/" : "/") + std::string(spec);
    std::optional<FileId> found;
    for (const auto id : files.by_basename(paths::basename(spec))) {
        if (files.path(id).ends_with(tail)) {
            const auto library = library_around(files.path(id));
            if (found || (!library.empty() && library != library_around(importer))) {
                return std::nullopt;
            }
            found = id;
        }
    }
    return found;
}

/// The headers of the C library of Linux, and those of Windows that come first.
constexpr std::string_view kSystemText =
    "aio.h aliases.h alloca.h ar.h argp.h argz.h assert.h byteswap.h complex.h cpio.h "
    "ctype.h dirent.h dlfcn.h elf.h endian.h envz.h err.h errno.h error.h execinfo.h "
    "fcntl.h features.h fenv.h float.h fmtmsg.h fnmatch.h fstab.h fts.h ftw.h gconv.h "
    "getopt.h glob.h grp.h gshadow.h iconv.h ifaddrs.h inttypes.h io.h iso646.h langinfo.h "
    "lastlog.h libgen.h libintl.h limits.h link.h locale.h malloc.h math.h mcheck.h "
    "memory.h mntent.h monetary.h mqueue.h ndbm.h netdb.h nl_types.h nss.h obstack.h "
    "paths.h poll.h printf.h process.h pthread.h pty.h pwd.h regex.h regexp.h resolv.h "
    "sched.h search.h semaphore.h setjmp.h sgtty.h shadow.h signal.h spawn.h stab.h "
    "stdalign.h stdarg.h stdatomic.h stdbit.h stdbool.h stdckdint.h stddef.h stdint.h "
    "stdio.h stdio_ext.h stdlib.h stdnoreturn.h string.h strings.h syscall.h sysexits.h "
    "syslog.h tar.h termio.h termios.h tgmath.h thread_db.h threads.h time.h ttyent.h "
    "uchar.h ucontext.h ulimit.h unistd.h utime.h utmp.h utmpx.h values.h wait.h wchar.h "
    "wctype.h windows.h winsock2.h wordexp.h";
constexpr auto kSystem = word_table<word_count(kSystemText)>(kSystemText);
static_assert(std::ranges::is_sorted(kSystem), "searched by halves");

} // namespace

bool system_header(std::string_view spec) {
    constexpr std::string_view dirs[]{"arpa",     "asm",  "asm-generic", "bits", "gnu",
                                      "linux",    "mach", "machine",     "net",  "netinet",
                                      "netinet6", "rpc",  "sys"};
    return std::ranges::binary_search(kSystem, spec) ||
           (spec.ends_with(".h") &&
            std::ranges::find(dirs, spec.substr(0, spec.find('/'))) != std::end(dirs));
}

ImportResolution resolve_c(const ImportRequest& r, const FileSet& files,
                           const ProjectConfig& config) {
    ImportResolution out;
    out.wildcard = true;
    const auto look_in = [&](std::string_view dir) {
        if (const auto p = paths::join(dir, r.spec); p && !ProjectConfig::is_outside(dir)) {
            add_if(files, *p, out.targets);
        }
    };
    if (!r.angled) {
        look_in(paths::dirname(r.importer));
    }
    const auto& dirs = config.include_dirs_for(r.importer, r.angled);
    const bool untold = config.lacks_include_dirs(r.importer);
    for (auto dir = dirs.begin(); dir != dirs.end() && out.targets.empty(); ++dir) {
        look_in(*dir);
    }
    // What no directory of a file's own compile command holds is not indexed.
    if (out.targets.empty() && !config.compiled(r.importer)) {
        look_in("include");
        look_in("");
        if (r.angled) {
            // No compiler looks beside the file for `<till.h>`, but a build we do not read may name
            // that directory. It does not where the system has the header, `<math.h>` in neovim's
            // directory with a math.h, nor does a file mean itself.
            if (out.targets.empty() && untold) {
                look_in(paths::dirname(r.importer));
            }
            const bool systems = !out.targets.empty() && system_header(r.spec);
            std::erase_if(out.targets, [&](FileId id) {
                const auto path = files.path(id);
                return path == r.importer || (systems && !path.starts_with("include/"));
            });
        }
        if (out.targets.empty() && untold && !system_header(r.spec)) {
            const auto only = only_header_ending_in(r.spec, r.angled, r.importer, files);
            if (only && !(r.angled && files.path(*only) == r.importer)) {
                out.targets.push_back(*only);
            }
        }
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
