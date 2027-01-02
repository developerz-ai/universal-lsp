// Which header an `#include` names: beside the file, then in the directories that its compile
// command or those of the others say (compile_commands.cpp), and where nobody says any, where most
// keep them.
#include "analysis/index/vendored.hpp"
#include "imports.hpp"
#include "paths.hpp"
#include "word_table.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve::detail {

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
    // A build may name both directories, and which of them first nobody here has read.
    out.perhaps = out.targets.size() > 1;
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
