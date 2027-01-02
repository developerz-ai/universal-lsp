// Which files an import of Python names.
//
// An absolute one starts at a root of sys.path, which is what whoever starts the program makes of
// it: the folder of a file that is run as a script, the one that the program is started in, and the
// one that holds a file's outermost package. The files settle most of that. A file that speaks of
// its own package, `from . import a` or `from shop.a import b`, is not run as a script, so its
// folder is no root: `import aiohttp` beside an aiohttp.py is the library's. Where nothing settles
// it, each place where Python may find the module is one (PythonLead), and the name is a guess.
#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/python_modules.hpp"
#include "imports.hpp"
#include "paths.hpp"
#include "word_table.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// The modules of Python's own library.
constexpr std::string_view kLibraryText =
    "abc aifc annotationlib antigravity argparse array ast asynchat asyncio asyncore atexit "
    "audioop base64 bdb binascii bisect builtins bz2 cProfile calendar cgi cgitb chunk "
    "cmath cmd code codecs codeop collections colorsys compileall compression concurrent "
    "configparser contextlib contextvars copy copyreg crypt csv ctypes curses dataclasses "
    "datetime dbm decimal difflib dis distutils doctest email encodings ensurepip enum "
    "errno faulthandler fcntl filecmp fileinput fnmatch fractions ftplib functools gc "
    "genericpath getopt getpass gettext glob graphlib grp gzip hashlib heapq hmac html http "
    "idlelib imaplib imghdr imp importlib inspect io ipaddress itertools json keyword "
    "lib2to3 linecache locale logging lzma mailbox mailcap marshal math mimetypes mmap "
    "modulefinder msilib msvcrt multiprocessing netrc nis nntplib nt ntpath nturl2path "
    "numbers opcode operator optparse os ossaudiodev pathlib pdb pickle pickletools pipes "
    "pkgutil platform plistlib poplib posix posixpath pprint profile profiling pstats pty "
    "pwd py_compile pyclbr pydoc pydoc_data pyexpat queue quopri random re readline reprlib "
    "resource rlcompleter runpy sched secrets select selectors shelve shlex shutil signal "
    "site smtpd smtplib sndhdr socket socketserver spwd sqlite3 ssl stat statistics string "
    "stringprep struct subprocess sunau symtable sys sysconfig syslog tabnanny tarfile "
    "telnetlib tempfile termios test textwrap this threading time timeit tkinter token "
    "tokenize tomllib trace traceback tracemalloc tty turtle turtledemo types typing "
    "unicodedata unittest urllib uu uuid venv warnings wave weakref webbrowser winreg "
    "winsound wsgiref xdrlib xml xmlrpc zipapp zipfile zipimport zlib zoneinfo";
constexpr auto kLibrary = word_table<word_count(kLibraryText)>(kLibraryText);
static_assert(std::ranges::is_sorted(kLibrary), "searched by halves");

/// Those that Python has before it looks for any file: built in, or read as it starts. No time.py
/// is ever what `import time` gives.
constexpr std::string_view kLoadedText =
    "abc atexit builtins codecs encodings errno faulthandler gc genericpath io itertools "
    "marshal os posix posixpath site stat sys time zipimport";
constexpr auto kLoaded = word_table<word_count(kLoadedText)>(kLoadedText);
static_assert(std::ranges::is_sorted(kLoaded), "searched by halves");

} // namespace

bool of_the_library(std::string_view module) {
    return std::ranges::binary_search(kLibrary, module);
}

namespace {

using Files = std::vector<FileId>;

/// A statement's module, whose files are looked for.
struct Asked {
    const ImportRequest& request;
    const ModuleFileLookup& files;
    std::string module; // as a path
    std::string_view first;
    /// The importer, which is called so itself: mostly the library's is meant, or one of a folder
    /// further up (means_itself).
    std::optional<FileId> itself;
};

void add(std::optional<FileId> id, Files& out) {
    if (id && std::ranges::find(out, *id) == out.end()) {
        out.push_back(*id);
    }
}

/// The file of the module at `path`. Beside a package of its name Python never gets to a till.py.
std::optional<FileId> module_at(const ModuleFileLookup& files, const std::string& path) {
    const auto package = files(path + "/__init__.py");
    return package ? package : files(path + ".py");
}

/// Whether `module` below `root` is out of reach, as `shop.till` is where shop.py is a file: Python
/// takes that before a folder shop/ without an `__init__.py`, and no module is in it.
bool cut_off(const ModuleFileLookup& files, std::string_view root, std::string_view module) {
    for (auto end = module.find('/'); end != std::string_view::npos;
         end = module.find('/', end + 1)) {
        std::string path(root);
        path += path.empty() ? "" : "/";
        path += module.substr(0, end);
        if (files(path + ".py") && !files(path + "/__init__.py")) {
            return true;
        }
    }
    return false;
}

/// The files that `from <module> import <members>` may mean below `root`, both as paths. No
/// `module`: `root` is what the dots of a relative import say, and that is a folder.
Files at(const ModuleFileLookup& files, std::string_view root, std::string_view module,
         std::span<const std::string_view> members) {
    Files out;
    const auto base = paths::join(root, module);
    if (!base) {
        return out;
    }
    const auto package = files(*base + "/__init__.py");
    const auto file = package || module.empty() ? std::nullopt : files(*base + ".py");
    add(package ? package : file, out);
    for (const auto name : file ? std::span<const std::string_view>{} : members) {
        add(module_at(files, (base->empty() ? "" : *base + "/") + std::string(name)), out);
    }
    return out.empty() || !cut_off(files, root, module) ? out : Files{};
}

/// Those of the module where `folder` is a root of sys.path.
Files in(const Asked& asked, std::string_view folder) {
    auto out = at(asked.files, folder, asked.module, asked.request.bound);
    if (asked.itself) {
        std::erase(out, *asked.itself);
    }
    return out;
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
/// importer: that of a folder nearer to the importer, or the workspace's own, which a caller that
/// `has_it` holds beside this one.
bool means_another(const Asked& asked, std::string_view dir, bool has_it) {
    const auto& files = asked.files;
    if (!has_it && (holds(files, "", asked.first) || holds(files, "src", asked.first))) {
        return true;
    }
    for (auto at = paths::dirname(asked.request.importer); at != dir; at = paths::dirname(at)) {
        if (!is_package(files, at) && holds(files, at, asked.first)) {
            return true;
        }
    }
    return false;
}

/// One that comes or goes says whether a folder is a package, and that where the import leads.
void watch_packages(const ImportRequest& r) {
    if (r.named_stems != nullptr) {
        r.named_stems->emplace_back("__init__");
    }
}

/// The folder that holds the importer's outermost package is on sys.path whenever the importer is
/// a part of that package: `backend` for `backend/app/api/main.py`, by the `__init__.py` of each
/// folder below it, or by an import that starts with the name of one, `app.models`. Any other
/// folder above the importer is when a project inside the workspace is run from there: `backend`
/// for `backend/tests/test_api.py`. A folder that is a package is none. `rooted`: the root of the
/// workspace or its `src` has the module too.
Files above(const Asked& asked, bool rooted) {
    auto below = paths::dirname(asked.request.importer);
    bool packages = true; // each folder from the importer's up to `below`
    for (auto dir = paths::dirname(below); !dir.empty(); dir = paths::dirname(dir)) {
        packages = packages && is_package(asked.files, below);
        if (auto found = in(asked, dir); !found.empty()) {
            watch_packages(asked.request);
            if (!is_package(asked.files, dir) &&
                (packages || paths::basename(below) == asked.first ||
                 !means_another(asked, dir, rooted))) {
                return found;
            }
        }
        below = dir;
    }
    return {};
}

/// Whether the importer speaks of the package that it is a part of: by a relative import, or by the
/// name of the outermost one. In app/main.py beside an app/app.py `import app` may be either, but
/// not `import app.store`.
bool speaks_of_its_package(const Asked& asked) {
    const auto& r = asked.request;
    if (r.facts == nullptr) {
        return false;
    }
    std::string_view outermost;
    for (auto dir = paths::dirname(r.importer); !dir.empty() && is_package(asked.files, dir);
         dir = paths::dirname(dir)) {
        outermost = paths::basename(dir);
    }
    return std::ranges::any_of(r.facts->imports.spec, [&](extract::StrRef each) {
        const auto spec = r.facts->str(each);
        const auto dot = spec.find('.');
        const bool either = outermost == asked.first && dot == std::string_view::npos;
        return dot == 0 || (!outermost.empty() && spec.substr(0, dot) == outermost && !either);
    });
}

/// Whether the importer's own folder, which has the module, is a root of sys.path: it is where the
/// file is run as a script, or as a test beside no `__init__.py`.
enum class Own : std::uint8_t { no, perhaps, yes };

Own own_folder(const Asked& asked) {
    const auto& r = asked.request;
    if (r.facts != nullptr && called_by_folder(*r.facts, r.importer, asked.first)) {
        return Own::no;
    }
    const bool library = of_the_library(asked.first);
    const bool part = speaks_of_its_package(asked);
    if (is_package(asked.files, paths::dirname(r.importer))) {
        const bool script = !library && !part && paths::basename(r.importer) != "__init__.py";
        return script ? Own::perhaps : Own::no;
    }
    // No `__init__.py` says that the folder is a package, and not every `from . import a` is one
    // that is reached.
    return library ? (part ? Own::no : Own::perhaps) : part ? Own::perhaps : Own::yes;
}

/// Whether `import aiohttp` in an aiohttp.py may be that very file: Python has it by that name once
/// another file has imported it so, or as soon as it asks for it where it runs as a script. In a
/// package it is another name's, `shop.aiohttp`. And who takes a name that the file has not means
/// the library. One that it has further down is not there yet, which who reads the module sees
/// (PythonBound).
bool means_itself(const Asked& asked) {
    const auto& r = asked.request;
    if (!asked.itself || is_package(asked.files, paths::dirname(r.importer)) ||
        own_folder(asked) == Own::no) {
        return false;
    }
    const auto& facts = *r.facts;
    const auto has = [&](std::string_view name) {
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.parent[d] == extract::kNone && facts.str(facts.defs.name[d]) == name) {
                return true;
            }
        }
        return false;
    };
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i];
             facts.str(im.spec[i]) == r.spec && k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto taken = facts.str(im.exported_names[k]);
            if (taken.empty() || has(taken)) { // `import aiohttp`, `from aiohttp import get`
                return true;
            }
        }
    }
    return false;
}

PythonLead lead(const ImportRequest& r, const ModuleFileLookup& files) {
    PythonLead out;
    const auto place = [&](Files found) {
        if (!found.empty() && std::ranges::find(out.places, found) == out.places.end()) {
            out.places.push_back(std::move(found));
        }
    };
    const auto dots = std::min(r.spec.find_first_not_of('.'), r.spec.size());
    std::string module(r.spec.substr(dots));
    std::ranges::replace(module, '.', '/');
    auto own = paths::dirname(r.importer);
    if (dots != 0) {
        for (std::size_t up = 1; up < dots; ++up) {
            if (own.empty()) {
                out.outside = true;
                return out;
            }
            own = paths::dirname(own);
        }
        place(at(files, own, module, r.bound));
        out.outside = out.places.empty();
        return out;
    }
    const auto first = r.spec.substr(0, r.spec.find('.'));
    if (std::ranges::binary_search(kLoaded, first)) {
        out.outside = true;
        return out;
    }
    const bool alone = first == r.spec && first == paths::stem(r.importer);
    const Asked asked{.request = r,
                      .files = files,
                      .module = std::move(module),
                      .first = first,
                      .itself = alone ? files(r.importer) : std::nullopt};
    auto beside = own.empty() ? Files{} : in(asked, own);
    auto here = Own::no;
    if (!beside.empty()) {
        watch_packages(r);
        here = own_folder(asked);
    }
    if (here == Own::yes) {
        place(beside);
    }
    // Of the root and `src` the one that the program is started in comes first on sys.path. That is
    // the root for a file in it, or one of the package there that the import speaks of.
    auto root = in(asked, "");
    const bool at_root = own.empty() || (r.importer.starts_with(first) &&
                                         r.importer.substr(first.size()).starts_with('/'));
    auto src = own == "src" ? Files{} : in(asked, "src");
    if (at_root && !root.empty() && !src.empty()) {
        // A folder with no `__init__.py` is taken where no root has a package or a file of the
        // name.
        watch_packages(r);
        if (holds(files, "", first) || !holds(files, "src", first)) {
            src.clear();
        }
    }
    const bool library = of_the_library(first);
    const bool rooted = !root.empty() || !src.empty();
    Files project;
    if (here != Own::yes && !library && !alone && !(rooted && at_root)) {
        // `import json` in far/json/read.py is the library's, run as a script or from the root.
        // That a folder above is a root as well nothing here says. Where both have the module, the
        // one that the program is started in decides.
        project = above(asked, rooted);
    }
    if (here == Own::perhaps) { // `python shop/main.py` finds shop/tool.py before any other
        place(std::move(beside));
        out.outside = library || (!rooted && project.empty());
    }
    if (at_root && !src.empty() && first != r.spec) {
        // Python looks for `till` of `shop.till` in the first `shop` that it finds. The root's has
        // none, so `src` is meant only where the program puts it before the root.
        watch_packages(r);
        out.outside = out.outside || holds(files, "", first);
    }
    place(std::move(root));
    place(std::move(src));
    place(std::move(project));
    out.outside = out.outside || out.places.empty();
    if (alone && r.facts != nullptr) {
        watch_packages(r);
        if (asked.itself && means_itself(asked)) {
            place({*asked.itself});
            out.outside = true;
        }
    }
    return out;
}

} // namespace

PythonLead python_lead(std::string_view importer, const extract::FileFacts& facts,
                       std::string_view spec, std::span<const std::string_view> members,
                       const ModuleFileLookup& lookup) {
    return lead({.language = "python",
                 .importer = importer,
                 .spec = spec,
                 .bound = members,
                 .facts = &facts},
                lookup);
}

bool python_package(const extract::FileFacts& facts, std::string_view importer,
                    std::string_view name, const ModuleFileLookup& lookup,
                    const std::function<bool(std::string_view)>& folder) {
    if (std::ranges::binary_search(kLoaded, name)) {
        return false;
    }
    if (!python_lead(importer, facts, name, {}, lookup).places.empty()) {
        return true;
    }
    const auto in = [&](std::string_view root) {
        const auto path = paths::join(root, name);
        return path && folder(*path);
    };
    for (auto root = paths::dirname(importer); !root.empty(); root = paths::dirname(root)) {
        if (in(root)) {
            return true;
        }
    }
    return in("") || in("src");
}

std::vector<FileId> PythonLead::files() const {
    Files out;
    for (const auto& each : places) {
        for (const auto file : each) {
            add(file, out);
        }
    }
    return out;
}

ImportResolution detail::resolve_python(const ImportRequest& r, const FileSet& files) {
    const auto leads = lead(r, [&](std::string_view path) { return files.find(path); });
    ImportResolution out;
    out.targets = leads.files();
    out.external = leads.places.empty();
    out.wildcard = std::ranges::find(r.bound, "*") != r.bound.end();
    out.perhaps = !leads.sure();
    return out;
}

} // namespace ulsp::analysis::resolve
