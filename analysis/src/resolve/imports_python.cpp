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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// The words of `text`, which is asked once for every import of a file, of each file that a
/// question looks at: they are searched by halves.
template <std::size_t N>
consteval std::array<std::string_view, N> words(std::string_view text) {
    std::array<std::string_view, N> out;
    for (auto& word : out) {
        word = text.substr(0, text.find(' '));
        text.remove_prefix(std::min(word.size() + 1, text.size()));
    }
    return out;
}

consteval std::size_t count(std::string_view text) {
    return static_cast<std::size_t>(std::ranges::count(text, ' ')) + 1;
}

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
constexpr auto kLibrary = words<count(kLibraryText)>(kLibraryText);
static_assert(std::ranges::is_sorted(kLibrary), "searched by halves");

/// Those that Python has before it looks for any file: built in, or read as it starts. No time.py
/// is ever what `import time` gives.
constexpr std::string_view kLoadedText =
    "abc atexit builtins codecs encodings errno faulthandler gc genericpath io itertools "
    "marshal os posix posixpath site stat sys time zipimport";
constexpr auto kLoaded = words<count(kLoadedText)>(kLoadedText);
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

/// The files that `from <base> import <members>` may mean, `base` as a path.
Files at(const ModuleFileLookup& files, const std::string& base,
         std::span<const std::string_view> members) {
    Files out;
    add(module_at(files, base), out);
    for (const auto name : members) {
        add(module_at(files, (base.empty() ? "" : base + "/") + std::string(name)), out);
    }
    return out;
}

/// Those of the module where `folder` is a root of sys.path.
Files in(const Asked& asked, std::string_view folder) {
    const auto base = paths::join(folder, asked.module);
    auto out = base ? at(asked.files, *base, asked.request.bound) : Files{};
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
/// importer: the workspace's own, or that of a folder nearer to the importer.
bool means_another(const Asked& asked, std::string_view dir) {
    const auto& files = asked.files;
    if (holds(files, "", asked.first) || holds(files, "src", asked.first)) {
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
/// for `backend/tests/test_api.py`. A folder that is a package is none.
Files above(const Asked& asked) {
    auto below = paths::dirname(asked.request.importer);
    bool packages = true; // each folder from the importer's up to `below`
    for (auto dir = paths::dirname(below); !dir.empty(); dir = paths::dirname(dir)) {
        packages = packages && is_package(asked.files, below);
        if (auto found = in(asked, dir); !found.empty()) {
            watch_packages(asked.request);
            if (!is_package(asked.files, dir) &&
                (packages || paths::basename(below) == asked.first || !means_another(asked, dir))) {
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
        if (const auto base = paths::join(own, module)) {
            place(at(files, *base, r.bound));
        }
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
    Files root; // the first that has it, as on sys.path
    for (const std::string_view folder : {"", "src"}) {
        root = root.empty() && (folder.empty() || folder != own) ? in(asked, folder) : root;
    }
    const bool library = of_the_library(first);
    if (here != Own::yes && root.empty() && !library && !alone) {
        // `import json` in far/json/read.py is the library's, run as a script or from the root.
        // That a folder above is a root as well nothing here says.
        root = above(asked);
    }
    // In a package it means the module of a root, if one has it: nobody gives a file of the package
    // that name for a script to find first.
    if (here == Own::perhaps && (library || root.empty())) {
        place(std::move(beside));
        out.outside = true;
    }
    place(std::move(root));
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
