// C and C++ include resolution.
#include "analysis/index/symbol_table.hpp"
#include "imports.hpp"
#include "paths.hpp"

#include <algorithm>
#include <optional>

namespace ulsp::analysis::resolve::detail {

namespace {

/// Trees the workspace excludes by default, as `index::path_flags` spells them:
/// `vendor/foo/include/boost/x.hpp` is a vendored copy of `<boost/x.hpp>`, not
/// the project's own header, so a unique suffix match there proves nothing.
bool vendored_path(std::string_view path) {
    const std::string p = "/" + std::string(path);
    for (const std::string_view seg :
         {"/third_party/", "/vendor/", "/node_modules/", "/generated/", "/__generated__/", "/dist/",
          "/build/", "/external/", "/extern/", "/deps/", "/.yarn/", "/bower_components/", "/Pods/",
          "/Carthage/"}) {
        if (p.find(seg) != std::string::npos) {
            return true;
        }
    }
    return false;
}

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
        const auto path = files.path(id);
        if (path.ends_with(tail)) {
            const bool vendored = (index::path_flags(path) & index::symbol_flags::vendored) != 0;
            if (found || vendored) {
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
            // A unique suffix alone does not certify an installed library's
            // header when the only match is a vendored copy of it.
            if (!vendored_path(files.path(*only))) {
                out.targets.push_back(*only);
            }
        }
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
