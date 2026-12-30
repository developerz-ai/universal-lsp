#include "imports.hpp"

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/python_modules.hpp"
#include "engine/core/error.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "shared_packages.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

void add(std::optional<FileId> id, std::vector<FileId>& out) {
    if (id && std::ranges::find(out, *id) == out.end()) {
        out.push_back(*id);
    }
}

void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out) {
    add(files.find(path), out);
}

std::string dotted_to_path(std::string_view dotted) {
    std::string out(dotted);
    std::ranges::replace(out, '.', '/');
    return out;
}

/// The files that `from <base> import <r.bound>` may mean, `base` as a path.
void add_python(const ImportRequest& r, const ModuleFileLookup& files, const std::string& base,
                std::vector<FileId>& out) {
    add(files(base + ".py"), out);
    add(files(base + "/__init__.py"), out);
    for (const auto name : r.bound) {
        const auto module = (base.empty() ? "" : base + "/") + std::string(name);
        add(files(module + ".py"), out);
        add(files(module + "/__init__.py"), out);
    }
}

/// `module` is a name of Python's own library, the modules that 3.12 to 3.14 dropped among them.
bool of_the_library(std::string_view module) {
    constexpr std::string_view names =
        " abc aifc annotationlib antigravity argparse array ast asynchat asyncio asyncore "
        "atexit audioop base64 bdb binascii bisect builtins bz2 cProfile calendar cgi cgitb "
        "chunk cmath cmd code codecs codeop collections colorsys compileall compression "
        "concurrent configparser contextlib contextvars copy copyreg crypt csv ctypes curses "
        "dataclasses datetime dbm decimal difflib dis distutils doctest email encodings "
        "ensurepip enum errno faulthandler fcntl filecmp fileinput fnmatch fractions ftplib "
        "functools gc genericpath getopt getpass gettext glob graphlib grp gzip hashlib "
        "heapq hmac html http idlelib imaplib imghdr imp importlib inspect io ipaddress "
        "itertools json keyword lib2to3 linecache locale logging lzma mailbox mailcap "
        "marshal math mimetypes mmap modulefinder msilib msvcrt multiprocessing netrc nis "
        "nntplib nt ntpath nturl2path numbers opcode operator optparse os ossaudiodev "
        "pathlib pdb pickle pickletools pipes pkgutil platform plistlib poplib posix "
        "posixpath pprint profile profiling pstats pty pwd py_compile pyclbr pydoc "
        "pydoc_data pyexpat queue quopri random re readline reprlib resource rlcompleter "
        "runpy sched secrets select selectors shelve shlex shutil signal site smtpd smtplib "
        "sndhdr socket socketserver spwd sqlite3 ssl stat statistics string stringprep "
        "struct subprocess sunau symtable sys sysconfig syslog tabnanny tarfile telnetlib "
        "tempfile termios test textwrap this threading time timeit tkinter token tokenize "
        "tomllib trace traceback tracemalloc tty turtle turtledemo types typing unicodedata "
        "unittest urllib uu uuid venv warnings wave weakref webbrowser winreg winsound "
        "wsgiref xdrlib xml xmlrpc zipapp zipfile zipimport zlib zoneinfo ";
    return names.find(" " + std::string(module) + " ") != std::string_view::npos;
}

bool is_package(const ModuleFileLookup& files, std::string_view dir) {
    return files(std::string(dir) + "/__init__.py").has_value();
}

/// `import <module>` finds something in `dir`, the root of the workspace for "".
bool holds(const ModuleFileLookup& files, std::string_view dir, std::string_view module) {
    const auto path = (dir.empty() ? "" : std::string(dir) + "/") + std::string(module);
    return files(path + ".py").has_value() || is_package(files, path);
}

/// `first`, of which the import names a part, is another one than that in `dir`, a folder above the
/// importer: the workspace's own, or that of a folder nearer to the importer.
bool means_another(const ImportRequest& r, const ModuleFileLookup& files, std::string_view first,
                   std::string_view dir) {
    const auto own = paths::dirname(r.importer);
    if (holds(files, "", first) || holds(files, "src", first) || holds(files, own, first)) {
        return true;
    }
    for (auto at = paths::dirname(own); at != dir; at = paths::dirname(at)) {
        if (!is_package(files, at) && holds(files, at, first)) {
            return true;
        }
    }
    return false;
}

/// The folder that holds the importer's outermost package is on sys.path whenever the importer is
/// a part of that package: `backend` for `backend/app/api/main.py`, by the `__init__.py` of each
/// folder below it, or by an import that starts with the name of one, `app.models`. Any other
/// folder above the importer is when a project inside the workspace is run from there: `backend`
/// for `backend/tests/test_api.py`. A folder that is a package is none.
void add_above(const ImportRequest& r, const ModuleFileLookup& files, std::vector<FileId>& out) {
    const auto module = dotted_to_path(r.spec);
    const auto first = std::string_view(module).substr(0, module.find('/'));
    auto below = paths::dirname(r.importer);
    bool packages = true; // each folder from the importer's up to `below`
    for (auto dir = paths::dirname(below); !dir.empty(); dir = paths::dirname(dir)) {
        packages = packages && is_package(files, below);
        std::vector<FileId> found;
        add_python(r, files, std::string(dir) + "/" + module, found);
        if (!found.empty()) {
            if (r.named_stems != nullptr) {
                r.named_stems->emplace_back("__init__"); // one that comes or goes changes this
            }
            if (!is_package(files, dir) && (packages || paths::basename(below) == first ||
                                            !means_another(r, files, first, dir))) {
                out = std::move(found);
                return;
            }
        }
        below = dir;
    }
}

ImportResolution resolve_python(const ImportRequest& r, const ModuleFileLookup& files) {
    ImportResolution out;
    std::string_view spec = r.spec;
    out.wildcard = std::ranges::find(r.bound, "*") != r.bound.end();
    std::vector<std::string> bases;
    if (spec.starts_with('.')) {
        std::string_view dir = paths::dirname(r.importer);
        std::size_t dots = 0;
        while (dots < spec.size() && spec[dots] == '.') {
            ++dots;
        }
        for (std::size_t up = 1; up < dots; ++up) {
            if (dir.empty()) {
                out.external = true;
                return out;
            }
            dir = paths::dirname(dir);
        }
        if (auto b = paths::join(dir, dotted_to_path(spec.substr(dots)))) {
            bases.push_back(std::move(*b));
        }
    } else {
        // sys.path roots: the importer's own directory, the workspace root, src/. Where none has
        // the module, a folder above the importer (add_above).
        const auto own = paths::dirname(r.importer);
        const auto first = spec.substr(0, spec.find('.'));
        // Its own directory is one when it is run as a script. `from html import escape` in a
        // package that has an html.py is the library's.
        const bool beside = !own.empty() && holds(files, own, first);
        const bool shadows = beside && of_the_library(first);
        if (shadows && r.named_stems != nullptr) {
            r.named_stems->emplace_back("__init__"); // one that comes or goes changes this
        }
        const bool another =
            (shadows && is_package(files, own)) ||
            (beside && r.facts != nullptr && called_by_folder(*r.facts, r.importer, first));
        for (const std::string_view root : {own, std::string_view{}, std::string_view{"src"}}) {
            if (another && root == own) {
                continue;
            }
            if (auto b = paths::join(root, dotted_to_path(spec))) {
                bases.push_back(std::move(*b));
            }
        }
    }
    for (const auto& base : bases) {
        add_python(r, files, base, out.targets);
        if (!out.targets.empty()) {
            break; // first root that has the module wins, as on sys.path
        }
    }
    // `import json` in far/json/read.py is the library's, run as a script or from the root. That a
    // folder above is a start as well nothing here says.
    if (out.targets.empty() && !spec.starts_with('.') &&
        !of_the_library(spec.substr(0, spec.find('.')))) {
        add_above(r, files, out.targets);
    }
    out.external = out.targets.empty();
    return out;
}

std::string with_slashes(std::string_view spec, std::string_view separator) {
    std::string out;
    for (std::size_t i = 0; i < spec.size();) {
        if (!separator.empty() && spec.substr(i).starts_with(separator)) {
            out += '/';
            i += separator.size();
        } else {
            out += spec[i++];
        }
    }
    return out;
}

/// What a `callback` resolver's `fn(spec, importing_file)` names: a
/// workspace-relative path, a list of them, or nothing (nil).
struct Named {
    std::vector<std::string> paths;
    /// The call failed (a Lua error, an overrun budget): the import is unknown.
    bool failed = false;
};

Named call_resolver(const ImportRequest& r, const parse::Language& language,
                    const plugin::ImportResolver& resolver) {
    if (!resolver.callback) {
        throw core::InvariantError("resolve::resolve_import",
                                   "a callback resolver of '" + std::string(language.id()) +
                                       "' without its function",
                                   "plugin::compile_rules sets ImportResolver::callback for one");
    }
    const std::array<plugin::Value, 2> args{std::string(r.spec), std::string(r.importer)};
    const auto result = language.callbacks().call(*resolver.callback, args);
    if (!result) {
        return {.paths = {}, .failed = true}; // counted against the plugin by the registry
    }
    const plugin::Value& value = result.value();
    Named out;
    if (const auto* one = std::get_if<std::string>(&value)) {
        out.paths.push_back(*one);
    } else if (const auto* many = std::get_if<std::vector<std::string>>(&value)) {
        out.paths = *many;
    } else if (!std::holds_alternative<std::monostate>(value)) {
        out.failed = true; // a number or a boolean names no file
    }
    return out;
}

// A plugin's `imports.resolvers`, in order (docs/plugins/schema.md): the first
// root of the first resolver with an existing candidate wins, with every
// candidate that exists under it. A callback's paths are workspace-relative.
ImportResolution resolve_with_rules(const ImportRequest& r, const FileSet& files,
                                    const parse::Language& language) {
    const plugin::ImportRules& rules = language.spec().imports;
    ImportResolution out;
    out.wildcard = rules.wildcard;
    for (const auto& resolver : rules.resolvers) {
        if (resolver.kind == plugin::ResolverKind::callback) {
            const Named named = call_resolver(r, language, resolver);
            if (named.failed) {
                return out; // unknown: neither a target nor external
            }
            for (const std::string& path : named.paths) {
                if (r.named_stems != nullptr) {
                    r.named_stems->emplace_back(paths::stem(path));
                }
                if (const auto inside = paths::join({}, path)) {
                    add_if(files, *inside, out.targets);
                }
            }
            if (!out.targets.empty()) {
                return out;
            }
            continue;
        }
        const auto rel = with_slashes(r.spec, resolver.separator);
        std::vector<std::string_view> roots;
        if (resolver.kind == plugin::ResolverKind::relative) {
            roots.push_back(paths::dirname(r.importer));
        } else {
            for (const std::string_view root : resolver.roots) {
                roots.push_back(root.ends_with('/') ? root.substr(0, root.size() - 1) : root);
            }
        }
        for (const auto root : roots) {
            const auto joined = paths::join(root, rel);
            if (!joined) {
                continue; // climbs above the workspace root
            }
            const std::string& base = *joined;
            if (resolver.suffixes.empty()) {
                add_if(files, base, out.targets);
            }
            for (const auto& suffix : resolver.suffixes) {
                add_if(files, base.ends_with(suffix) ? base : base + suffix, out.targets);
            }
            if (!out.targets.empty()) {
                return out;
            }
        }
    }
    out.external = true;
    return out;
}

} // namespace

ImportResolution resolve_import(const ImportRequest& request, Workspace& ws) {
    const auto& files = ws.files;
    const auto& config = ws.config;
    const auto lang = request.language;
    const auto* language = ws.languages.find(lang);
    const auto native = [&](auto&& resolve) {
        // One source per language: a plugin table resolution would ignore is a bug.
        if (language != nullptr && !language->spec().imports.resolvers.empty()) {
            throw core::InvariantError(
                "resolve::resolve_import",
                "plugin for '" + std::string(lang) +
                    "' declares imports.resolvers, but the language resolves natively",
                "remove imports.resolvers from plugins/" + std::string(lang) + "/plugin.lua");
        }
        return resolve();
    };
    if (lang == "typescript" || lang == "tsx" || lang == "javascript") {
        return native([&] { return detail::resolve_js(request, files, config); });
    }
    if (lang == "python") {
        return native([&] {
            return resolve_python(request, [&](std::string_view path) { return files.find(path); });
        });
    }
    if (lang == "rust") {
        return native([] { return ImportResolution{}; }); // Lookup::rust_imports, once all are read
    }
    if (lang == "go") {
        return native([&] { return detail::resolve_go(request, ws); });
    }
    if (lang == "swift") {
        return native([&] { return detail::resolve_swift(request, ws.files); });
    }
    if (rules_of(ws, lang).receivers.unseen_names == extract::UnseenNames::package &&
        language->spec().imports.resolvers.empty()) {
        return detail::resolve_jvm(request, ws);
    }
    if (lang == "elixir") {
        return detail::resolve_elixir(request, ws);
    }
    if (lang == "c" || lang == "cpp") {
        return native([&] { return detail::resolve_c(request, files, config); });
    }
    constexpr std::string_view here = "__DIR__";
    const bool from_here = std::ranges::find(request.bound, here) != request.bound.end();
    if (lang == "php" && !request.bound.empty() && !from_here) {
        // `use A\B\C`, `use function A\f` and `use Foo` bind a name. A require binds none:
        // a path, the plugin's resolvers only.
        return detail::resolve_php_use(request, ws);
    }
    if (lang == "php" && from_here) {
        // `require __DIR__ . '/Repo.php'`, from the requiring file's directory.
        ImportResolution out;
        auto rest = request.spec.substr(here.size());
        rest.remove_prefix(std::min(rest.find_first_not_of('/'), rest.size()));
        if (const auto path = paths::join(paths::dirname(request.importer), rest)) {
            add_if(files, *path, out.targets);
        }
        out.external = out.targets.empty();
        return out;
    }
    if (language == nullptr) {
        return {.targets = {},
                .external = true,
                .wildcard = false,
                .original = {},
                .implicit_binding = {}};
    }
    auto found = resolve_with_rules(request, files, *language);
    return lang == "scss" ? detail::or_partial(std::move(found), request, files) : found;
}

std::vector<FileId> python_modules(std::string_view importer, const extract::FileFacts& facts,
                                   std::string_view spec, std::span<const std::string_view> members,
                                   const ModuleFileLookup& lookup) {
    return resolve_python({.language = "python",
                           .importer = importer,
                           .spec = spec,
                           .bound = members,
                           .facts = &facts},
                          lookup)
        .targets;
}

ImportResolution resolve_statement(Workspace& ws, const FileRecord& record, std::string_view path,
                                   std::uint32_t i, std::vector<std::string>* named_stems) {
    const auto& facts = record.surface();
    const auto bound =
        record.language == "python" ? python_members(facts, i) : bound_names(facts, i);
    if (record.language == "csharp") {
        return bound.empty() ? detail::resolve_csharp_namespace(ws, record, i)
                             : detail::resolve_csharp_alias(ws, record, i);
    }
    return resolve_import({.language = record.language,
                           .importer = path,
                           .spec = facts.str(facts.imports.spec[i]),
                           .bound = bound,
                           .angled = std::ranges::binary_search(facts.cpp->angled, i),
                           .facts = &facts,
                           .named_stems = named_stems},
                          ws);
}

void detail::watch_import(Workspace& ws, std::string_view language, std::string_view spec,
                          ImportResolution& imp, FlatSet<Sid>& consulted) {
    if (language == "csharp" && imp.wildcard) {
        // A namespace's own name, and its last part: what a file gaining
        // or losing it is indexed by.
        consulted.insert(ws.strings.intern(imp.original));
        consulted.insert(ws.strings.intern(spec.substr(spec.rfind('.') + 1)));
    }
    if (language == "go") { // a package renamed is bound under another name
        consulted.insert(ws.strings.intern(imp.implicit_binding));
    }
    if (language == "elixir") { // `defmodule A.B` is named whole, `B` nested in A is not
        consulted.insert(ws.strings.intern(spec));
        consulted.insert(ws.strings.intern(spec.substr(spec.rfind('.') + 1)));
    }
    const auto unseen = rules_of(ws, language).receivers.unseen_names;
    if (unseen == extract::UnseenNames::package && imp.wildcard) {
        auto owner = spec.substr(0, spec.size() - 2);
        if (owner.starts_with("static ")) {
            owner.remove_prefix(7);
        } else {
            consulted.insert(ws.strings.intern(owner));
        }
        consulted.insert(ws.strings.intern(owner.substr(owner.rfind('.') + 1)));
    }
    if (unseen == extract::UnseenNames::package && spec.starts_with("static ") && !imp.wildcard) {
        const auto owner = spec.substr(7, spec.rfind('.') - 7);
        consulted.insert(ws.strings.intern(owner.substr(owner.rfind('.') + 1)));
    }
    if (imp.declaring_only) {
        const auto declared = ws.strings.intern(imp.original);
        // A declaration added to a candidate invalidates even an import
        // that currently has no matching target.
        consulted.insert(declared);
        if (language == "csharp") {
            return;
        }
        std::erase_if(imp.targets, [&](FileId t) {
            const auto& target = ws.records[t];
            return !names_file_class(ws, target, spec) &&
                   std::ranges::none_of(target.by_name.find(declared), [&](std::uint32_t row) {
                       ws.candidates_examined.step();
                       return (!spec.starts_with("static ") || target.is_static(row)) &&
                              (language != "php" || accepts(php_use_kind(spec) == kPhpFunction
                                                                ? extract::RefContext::call
                                                            : php_use_kind(spec) == kPhpConst
                                                                ? extract::RefContext::read
                                                                : extract::RefContext::type,
                                                            target.surface().defs.kind[row])) &&
                              target.declares_import(spec, row);
                   });
        });
    }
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
        if (c == '/' || c == '.' || c == ':' || c == '{' || c == '}' || c == ',' || c == ' ' ||
            c == '\\') {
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

std::vector<std::string_view> file_stems(std::string_view path, const FileSet& files) {
    std::vector<std::string_view> out{paths::stem(path), {}};
    if (const auto dir = paths::basename(paths::dirname(path)); !dir.empty()) {
        out.push_back(dir);
    }
    std::ranges::copy(swift_modules(path, files), std::back_inserter(out));
    return out;
}

} // namespace ulsp::analysis::resolve
