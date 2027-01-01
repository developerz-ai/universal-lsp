#include "engine/update/replace.hpp"

#include "engine/core/move_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/shell_word.hpp"

#include <algorithm>
#include <cctype>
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

/// Beside the binary, 30 MB each: a new one, until it is in place, or a copy on its way to be the
/// previous one. Whoever replaces a binary holds the lock on updates: nobody else stages here.
constexpr std::string_view kStaged = ".ulsp.new-";
/// A previous binary that still ran when another took its name.
constexpr std::string_view kStillRan = ".ulsp.old-";
/// The binary a rollback takes out, while the two change places.
constexpr std::string_view kSwapped = ".ulsp.swap-";

/// Whether `name` is `prefix` and the number of a process, as one here is called: `kept-` before it
/// for a copy, `.exe` behind it for one that Windows runs. A `.ulsp.swap-notes` is somebody else's.
bool is_ours(std::string_view name, std::string_view prefix) {
    if (!name.starts_with(prefix)) {
        return false;
    }
    name.remove_prefix(prefix.size());
    if (constexpr std::string_view kept = "kept-"; name.starts_with(kept)) {
        name.remove_prefix(kept.size());
    }
    if (constexpr std::string_view exe = ".exe"; name.ends_with(exe)) {
        name.remove_suffix(exe.size());
    }
    return !name.empty() && name.find_first_not_of("0123456789") == std::string_view::npos;
}

std::vector<fs::path> named(const fs::path& dir, std::string_view prefix) {
    std::vector<fs::path> found;
    std::error_code error;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
        if (is_ours(it->path().filename().string(), prefix)) {
            found.push_back(it->path());
        }
    }
    return found;
}

/// Ends what an update or a rollback that was killed, or failed half way, has begun. What it left
/// beside `target` goes, but where there is no previous binary a copy it took out is that: the only
/// one there is to go back to.
core::Result<std::monostate> finish_the_last(const fs::path& target) {
    const fs::path previous = previous_path(target);
    std::error_code error;
    if (is_previous(target)) {
#if defined(_WIN32)
        const fs::path installed = sibling(target, "ulsp.exe");
#else
        const fs::path installed = sibling(target, "ulsp");
#endif
        return core::fail(core::IoError(
            "update::replace", target.string() + " is the copy an update keeps to go back to",
            "put it back first: " + put_back_by_hand(installed)));
    }
    if (!fs::is_regular_file(target, error)) {
        // Killed on Windows between two moves: one of the copies is all there is.
        return core::fail(
            core::IoError("update::replace", target.string() + ": there is none",
                          "put the copy beside it back: " + put_back_by_hand(target)));
    }
    for (const std::string_view taken_out : {kSwapped, kStillRan}) {
        for (const fs::path& file : named(target.parent_path(), taken_out)) {
            if (fs::is_regular_file(previous, error)) {
                fs::remove(file, error); // one that runs on Windows stays, until the next time
            } else {
                error = core::move_file(file, previous); // refused, it stays what it is
            }
        }
    }
    for (const fs::path& file : named(target.parent_path(), kStaged)) {
        fs::remove(file, error);
    }
    return std::monostate{};
}

/// `to` becomes a second name (or, failing that, a copy) of `from`, which stays but on Windows.
/// What `to` was goes once that is in its place.
core::Result<std::monostate> keep_copy(const fs::path& from, const fs::path& to) {
    std::error_code error;
    std::error_code ignored;
#if defined(_WIN32)
    // A running image can be renamed but neither replaced nor removed: the old binary moves aside
    // instead of gaining a second name, and so does the one before it, whose session may be open.
    const fs::path aside = sibling(to, std::string(kStillRan) + pid_suffix() + ".exe");
    if (fs::exists(to, ignored)) {
        error = core::move_file(to, aside);
    }
    if (!error) {
        error = core::move_file(from, to);
        if (error) {
            ignored = core::move_file(aside, to);
        } else {
            fs::remove(aside, ignored); // or the next time, if it runs
        }
    }
#else
    const fs::path beside = sibling(to, std::string(kStaged) + "kept-" + pid_suffix());
    fs::create_hard_link(from, beside, error);
    if (error) {
        error.clear();
        fs::copy_file(from, beside, fs::copy_options::overwrite_existing, error);
    }
    if (!error) {
        error = core::move_file(beside, to);
    }
    fs::remove(beside, ignored); // still there if that failed, or if `to` was this file already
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

bool is_previous(const fs::path& executable) {
    const fs::path previous = previous_path(executable);
    if (executable.filename() == previous.filename()) {
        return true;
    }
    std::error_code ignored; // one of them is not there
    if (!fs::equivalent(executable, previous, ignored)) {
        return false;
    }
    // One file with two names is no such spelling: killed half way, an update leaves both. But the
    // one name in another case is, however many others the file has.
    const auto low = [](unsigned char c) { return std::tolower(c); };
    return fs::hard_link_count(executable, ignored) == 1 ||
           std::ranges::equal(core::path_to_utf8(executable.filename()),
                              core::path_to_utf8(previous.filename()), {}, low, low);
}

std::string put_back_by_hand(const fs::path& target) {
    const std::string previous = previous_path(target).string();
#if defined(_WIN32)
    // By its -Path, `tools[1]` is a pattern.
    return "Move-Item -Force -LiteralPath " + core::powershell_word(previous) + " " +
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
    if (core::Result<std::monostate> finished = finish_the_last(target); !finished) {
        return finished;
    }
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
    if (core::Result<std::monostate> finished = finish_the_last(target); !finished) {
        return finished;
    }
    const fs::path previous = previous_path(target);
    std::error_code error;
    if (!fs::is_regular_file(previous, error)) {
        return core::fail(core::ConfigError(
            "update::rollback", "no previous binary at " + previous.string(),
            "rollback restores the binary `ulsp update` replaced; there has been no update "
            "from this location yet"));
    }
    if (fs::equivalent(previous, target, error)) { // killed before the new one was in its place
        return core::fail(core::ConfigError(
            "update::rollback", previous.string() + " is " + target.string() + " itself",
            "an update was stopped before it replaced anything, so there is nothing to undo: run "
            "`ulsp update` again"));
    }
    if (core::Result<std::monostate> accepted = accept(previous); !accepted) {
        return accepted;
    }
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
            return core::fail(core::IoError("update::rollback",
                                            target.string() +
                                                ": cannot restore the previous binary (" + why +
                                                "), nor put this one back",
                                            "in PowerShell: Move-Item -Force -LiteralPath " +
                                                core::powershell_word(swap.string()) + " " +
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
            "it stays at " + swap.string() +
                ", and the next `ulsp update --rollback` puts it back once nothing is in the way "
                "of that name"));
    }
    sync_dir(target.parent_path());
    return std::monostate{};
}

} // namespace ulsp::update
