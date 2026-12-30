#include "engine/update/replace.hpp"

#include "engine/core/move_file.hpp"
#include "engine/core/shell_word.hpp"

#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

namespace ulsp::update {
namespace fs = std::filesystem;

namespace {

core::IoError replace_error(const fs::path& path, const std::string& problem) {
    return core::IoError("update::replace", path.string() + ": " + problem,
                         "make the directory writable by this user (or re-run with the rights "
                         "that installed it); the installed binary was left unchanged");
}

fs::path sibling(const fs::path& target, const std::string& name) {
    return target.parent_path() / name;
}

#if defined(_WIN32)
core::Result<std::monostate> write_new(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) {
        return core::fail(replace_error(path, "cannot write the new binary"));
    }
    return std::monostate{};
}

void sync_dir(const fs::path& /*dir*/) {}

std::string pid_suffix() {
    return std::to_string(::_getpid());
}
#else
core::Result<std::monostate> write_new(const fs::path& path, std::string_view bytes) {
    const core::UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700));
    if (!fd.valid()) {
        return core::fail(replace_error(path, std::strerror(errno)));
    }
    std::size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t n = ::write(fd.get(), bytes.data() + written, bytes.size() - written);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return core::fail(replace_error(path, std::string("write: ") + std::strerror(errno)));
        }
        written += static_cast<std::size_t>(n);
    }
    // 0755 regardless of umask: it is a program on PATH.
    if (::fchmod(fd.get(), 0755) != 0 || ::fsync(fd.get()) != 0) {
        return core::fail(
            replace_error(path, std::string("fchmod/fsync: ") + std::strerror(errno)));
    }
    return std::monostate{};
}

/// Makes the renames themselves durable. They are done and seen whatever this comes to: after a
/// power loss the name is the old binary's or the new one's, and both are whole.
void sync_dir(const fs::path& dir) {
    const core::UniqueFd fd(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (fd.valid()) {
        static_cast<void>(::fsync(fd.get()));
    }
}

std::string pid_suffix() {
    return std::to_string(::getpid());
}
#endif

/// Left by an update or a rollback that was killed, 30 MB each, or an older binary that still ran
/// when it was to go. Whoever replaces a binary holds the lock on updates: nobody else stages here.
constexpr std::string_view kStaged = ".ulsp.new-";
constexpr std::string_view kStillRan = ".ulsp.old-";
/// The binary a rollback takes out, while the two change places.
constexpr std::string_view kSwapped = ".ulsp.swap-";

void remove_leftovers(const fs::path& dir) {
    std::error_code error;
    std::vector<fs::path> leftovers;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with(kStaged) || name.starts_with(kStillRan) ||
            name.starts_with(kSwapped)) {
            leftovers.push_back(it->path());
        }
    }
    for (const fs::path& file : leftovers) {
        fs::remove(file, error); // one that runs on Windows stays, until the next time
    }
}

/// `to` becomes a second name (or, failing that, a copy) of `from`; `from` stays.
core::Result<std::monostate> keep_copy(const fs::path& from, const fs::path& to) {
    std::error_code error;
    fs::remove(to, error);
#if defined(_WIN32)
    if (error) { // a session of the version before is still open: it can be renamed, not removed
        error = core::move_file(to, sibling(to, std::string(kStillRan) + pid_suffix() + ".exe"));
    }
#endif
    if (error) {
        return core::fail(replace_error(to, "cannot remove: " + error.message()));
    }
#if defined(_WIN32)
    // A running image can be renamed but not replaced in place, so on Windows
    // the old binary moves aside instead of gaining a second name.
    error = core::move_file(from, to);
#else
    fs::create_hard_link(from, to, error);
    if (error) {
        error.clear();
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, error);
    }
#endif
    if (error) {
        return core::fail(replace_error(to, "cannot keep the previous binary: " + error.message()));
    }
    return std::monostate{};
}

} // namespace

fs::path previous_path(const fs::path& target) {
#if defined(_WIN32)
    return sibling(target, ".ulsp.previous.exe");
#else
    return sibling(target, ".ulsp.previous");
#endif
}

std::string put_back_by_hand(const fs::path& target) {
    const std::string previous = previous_path(target).string();
#if defined(_WIN32)
    return "Move-Item -Force " + core::powershell_word(previous) + " " +
           core::powershell_word(target.string());
#else
    return "mv " + core::shell_word(previous) + " " + core::shell_word(target.string());
#endif
}

core::Result<std::monostate> replace_binary(const fs::path& target, std::string_view bytes,
                                            const Accept& accept) {
    std::string name = std::string(kStaged) + pid_suffix();
#if defined(_WIN32)
    name += ".exe"; // it is run
#endif
    const fs::path staging = sibling(target, name);
    std::error_code error;
    remove_leftovers(target.parent_path());
    if (core::Result<std::monostate> written = write_new(staging, bytes); !written) {
        fs::remove(staging, error);
        return written;
    }
    // Before the previous binary goes: refused, there is still one to roll back to.
    if (core::Result<std::monostate> accepted = accept(staging); !accepted) {
        fs::remove(staging, error);
        return accepted;
    }
    const fs::path previous = previous_path(target);
    if (core::Result<std::monostate> kept = keep_copy(target, previous); !kept) {
        fs::remove(staging, error);
        return kept;
    }
    error = core::move_file(staging, target);
    if (error) {
        const std::string why = error.message();
#if defined(_WIN32)
        error = core::move_file(previous, target); // put the running image back
        if (error) {
            return core::fail(core::IoError("update::replace",
                                            target.string() + ": cannot move the new binary in (" +
                                                why + "), nor the old one back",
                                            "in PowerShell: " + put_back_by_hand(target)));
        }
#endif
        fs::remove(staging, error);
        return core::fail(replace_error(target, "cannot move the new binary in: " + why));
    }
    sync_dir(target.parent_path());
    return std::monostate{};
}

core::Result<std::monostate> rollback_binary(const fs::path& target, const Accept& accept) {
    const fs::path previous = previous_path(target);
    std::error_code error;
    if (!fs::is_regular_file(previous, error)) {
        return core::fail(core::ConfigError(
            "update::rollback", "no previous binary at " + previous.string(),
            "rollback restores the binary `ulsp update` replaced; there has been no update "
            "from this location yet"));
    }
    if (core::Result<std::monostate> accepted = accept(previous); !accepted) {
        return accepted;
    }
    remove_leftovers(target.parent_path());
    const fs::path swap = sibling(target, std::string(kSwapped) + pid_suffix());
    if (core::Result<std::monostate> kept = keep_copy(target, swap); !kept) {
        return kept;
    }
    error = core::move_file(previous, target);
    if (error) {
        const std::string why = error.message();
#if defined(_WIN32)
        error = core::move_file(swap, target); // put the running image back
        if (error) {
            return core::fail(core::IoError(
                "update::rollback",
                target.string() + ": cannot restore the previous binary (" + why +
                    "), nor put this one back",
                "in PowerShell: Move-Item -Force " + core::powershell_word(swap.string()) + " " +
                    core::powershell_word(target.string())));
        }
#else
        fs::remove(swap, error); // a second name of `target`, which is as it was
#endif
        return core::fail(replace_error(target, "cannot restore the previous binary: " + why));
    }
    error = core::move_file(swap, previous);
    if (error) {
        return core::fail(core::IoError(
            "update::rollback",
            target.string() + " is rolled back, but the binary it replaced cannot be kept as " +
                previous.string() + ": " + error.message(),
            "it is at " + swap.string() + ": move it there by hand to be able to undo this"));
    }
    sync_dir(target.parent_path());
    return std::monostate{};
}

} // namespace ulsp::update
