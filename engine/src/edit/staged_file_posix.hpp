// The staged file on Linux and macOS (staged_write.hpp), in a directory of its
// own that no other account can enter.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_FILE_POSIX_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_FILE_POSIX_HPP

#if !defined(_WIN32)
#include "engine/core/handles.hpp"
#include "file_access_posix.hpp"
#include "file_names_posix.hpp"
#include "staged_swap.hpp"
#include "staging_record.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::edit::detail {

/// `tag` is its record (staging_record.hpp), for whoever finds it after a crash.
inline std::string random_staging_name(const std::string& tag = {}) {
    std::random_device random;
    return staging_prefix + tag + std::to_string(random());
}

/// Refuses a file that this account may not write: to swap another in its place asks its directory
/// alone.
inline void require_writable(const fs::path& path) {
    if (::access(path.c_str(), W_OK) != 0 &&
        (errno == EACCES || errno == EPERM || errno == EROFS)) {
        cannot("write", path, errno, writable_fix);
    }
}

/// A fresh 0700 directory in `parent`, gone with everything the staging wrote
/// (RAII). Not a core::PrivateDir, which refuses a parent that a shared group
/// may write: one a team edits. Someone who may write there can rename or
/// replace this directory's entry, so every use opens it again and goes on only
/// when device and inode are those of the one made here. Those cannot come to
/// mean another directory: no other account can enter this one to remove the
/// staged file, a directory that is not empty cannot be removed, and an inode in
/// use is not given out again. It keeps no descriptor between uses, because one
/// edit may stage more files than a process may have open (macOS allows 256).
class StagingDir {
public:
    struct Open {
        core::UniqueFd parent;
        core::UniqueFd dir;
    };

    /// Below `root`, if there is one, `parent` is reached by directories alone (open_dir).
    StagingDir(fs::path root, fs::path parent, const std::function<std::string()>& next_name)
        : root_(std::move(root)), parent_(std::move(parent)) {
        const core::UniqueFd in = open_parent();
        constexpr int attempts = 16;
        for (int i = 1; in.valid(); ++i) {
            name_ = next_name();
            in_hand_.emplace(name_); // before anybody can see it
            if (::mkdirat(in.get(), name_.c_str(), S_IRWXU) == 0) {
                break;
            }
            if (errno != EEXIST || i == attempts) {
                cannot("create", path(), errno, space_fix);
            }
        }
        const core::UniqueFd made = in.valid() ? adopt(in.get()) : core::UniqueFd();
        if (!made.valid()) {
            cannot("stage in", parent_, errno, space_fix); // what was made stays, empty
        }
    }

    ~StagingDir() {
        if (kept_) {
            return;
        }
        const Open here = open();
        if (here.dir.valid()) {
            if (!file_.empty()) {
                ::unlinkat(here.dir.get(), file_.c_str(), 0);
            }
            ::unlinkat(here.parent.get(), name_.c_str(), AT_REMOVEDIR); // only an empty one goes
        }
    }

    StagingDir(const StagingDir&) = delete;
    StagingDir& operator=(const StagingDir&) = delete;
    StagingDir(StagingDir&&) = delete;
    StagingDir& operator=(StagingDir&&) = delete;

    fs::path path() const { return parent_ / name_; }

    /// Both empty, with errno set, when the name no longer is the directory made here.
    Open open() const {
        Open here{open_parent(), {}};
        if (here.parent.valid()) {
            here.dir = open_private(here.parent.get());
        }

        struct stat found {};

        if (!here.dir.valid() || ::fstat(here.dir.get(), &found) != 0 || found.st_dev != device_ ||
            found.st_ino != inode_) {
            errno = here.dir.valid() ? ESTALE : errno;
            return {};
        }
        return here;
    }

    /// The one file of this edit in it, to be removed with it; empty: there is none.
    void holds(std::string file) { file_ = std::move(file); }

    void keep() noexcept { kept_ = true; }

private:
    core::UniqueFd open_parent() const { return open_dir(root_, parent_); }

    core::UniqueFd open_private(int parent) const {
        return core::UniqueFd(
            ::openat(parent, name_.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    }

    /// Opens the new directory and remembers it, once no other account can enter it.
    core::UniqueFd adopt(int parent) {
        struct stat made {};

        // A umask can take the owner's own bits, and then it cannot be opened.
        if (::fstatat(parent, name_.c_str(), &made, AT_SYMLINK_NOFOLLOW) != 0 ||
            ((made.st_mode & S_IRWXU) != S_IRWXU &&
             ::fchmodat(parent, name_.c_str(), S_IRWXU, AT_SYMLINK_NOFOLLOW) != 0)) {
            return {};
        }
        core::UniqueFd dir = open_private(parent);
        if (!dir.valid() || ::fstat(dir.get(), &made) != 0) {
            return {};
        }
#if defined(__APPLE__)
        // Inherited entries grant access beyond the mode.
        if (!FileAccess::clear_acl(dir.get()) || !core::detail::staging_acl_is_private(dir.get())) {
            return {};
        }
#endif
        std::error_code ignored; // then it is not empty either
        if (made.st_uid != ::geteuid() || (made.st_mode & 0777U) != S_IRWXU ||
            !fs::is_empty(path(), ignored)) {
            errno = EPERM; // somebody put another one in its place
            return {};
        }
        device_ = made.st_dev;
        inode_ = made.st_ino;
        return dir;
    }

    fs::path root_;
    fs::path parent_;
    std::string name_;
    std::optional<InHand> in_hand_;
    std::string file_;
    dev_t device_ = 0;
    ino_t inode_ = 0;
    bool kept_ = false;
};

/// A file taken out of its place, into a staging directory beside it: no walk or watch sees it
/// there, and what a crash leaves is known by its name.
class AsideFile {
public:
    /// `path` is below `root`.
    AsideFile(const fs::path& root, const fs::path& path, const std::string& tag)
        : name_(core::path_to_utf8(path.filename())),
          dir_(root, path.parent_path(), [&tag] { return random_staging_name(tag); }) {}

    fs::path path() const { return dir_.path() / name_; }

    /// Nobody who has it open is waited for: that is Windows'.
    std::error_code take(bool /*wait*/) {
        const auto here = dir_.open();
        if (!here.dir.valid() ||
            ::renameat(here.parent.get(), name_.c_str(), here.dir.get(), name_.c_str()) != 0) {
            return {errno, std::system_category()};
        }
        return {};
    }

    /// Whether it is gone for good.
    bool remove() {
        const auto here = dir_.open();
        return here.dir.valid() &&
               (::unlinkat(here.dir.get(), name_.c_str(), 0) == 0 || errno == ENOENT);
    }

    /// Back to its place, unless something else is there: then it stays here.
    bool put_back() {
        const auto here = dir_.open();
        if (!here.dir.valid() ||
            move_new(here.dir.get(), name_.c_str(), here.parent.get(), name_.c_str())) {
            dir_.keep();
            return false;
        }
        return true;
    }

private:
    std::string name_;
    StagingDir dir_;
};

/// Why the disk of the directory `dir` cannot put a file back into its place for certain
/// (move_new); no error: it can. Tried with a file of its own, for it does not say.
inline std::error_code put_back_refused(const fs::path& root, const fs::path& dir) {
    StagingDir probe(root, dir, [] { return random_staging_name(); });
    const auto here = probe.open();
    const core::UniqueFd file(
        ::openat(here.dir.get(), "a", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (!file.valid()) {
        cannot("create", probe.path() / "a", errno, space_fix);
    }
    const auto refused = move_new(here.dir.get(), "a", here.dir.get(), "b");
    probe.holds(refused ? "a" : "b");
    return refused;
}

/// The target's new text, in its staging directory under the target's own name.
/// `original` is the file whose access rules it takes, none for a new one. `tag` as for AsideFile,
/// `root` as for StagingDir.
class StagedFile {
public:
    StagedFile(const fs::path& target, std::string_view text,
               const std::optional<fs::path>& original, const std::string& tag = {},
               const fs::path& root = {}, bool strict = false)
        : target_(target), name_(core::path_to_utf8(target.filename())),
          dir_(root, target.has_parent_path() ? target.parent_path() : fs::path("."),
               [&tag] { return random_staging_name(tag); }),
          strict_(strict) {
        const auto here = open();
        link_ = link_text(here.parent.get());
        if (original) {
            require_movable(target_);
            constexpr int flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC;
            const auto ordinary = [&] { return core::UniqueFd(::open(original->c_str(), flags)); };
            const auto source = strict_ ? open_move_entry(root, *original) : ordinary();

            struct stat info {};

            if (!source.valid() || ::fstat(source.get(), &info) != 0) {
                cannot("read", target_, errno, "check the file is readable");
            }
            if (!S_ISREG(info.st_mode)) {
                throw core::IoError("edit::atomic_write",
                                    core::path_to_utf8(target_) + " is not a regular file",
                                    "edit regular files only");
            }
            access_ = FileAccess::read(source.get());
            if (strict_ && !(original_ = eligible_entry(source.get()))) {
                cannot("preserve the links or metadata of", *original, ENOTSUP, "move it by hand");
            }
            if (!access_) {
                cannot("read the access rules of", target_, errno, "edit it by hand");
            }
        }
        // Owner-only until the text is complete and the original's rules are on it.
        constexpr int create_flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC;
        core::UniqueFd file(
            ::openat(here.dir.get(), unfinished_name, create_flags, original ? 0600 : 0666));
        if (!file.valid()) {
            cannot("create", path(), errno, space_fix);
        }
        dir_.holds(unfinished_name); // only now: what was there before is not ours to remove
        if (original && !FileAccess::clear_acl(file.get())) {
            cannot("create", path(), errno, space_fix);
        }
        while (!text.empty()) {
            const auto n = ::write(file.get(), text.data(), text.size());
            if (n < 0 && errno != EINTR) {
                cannot("write", path(), errno, space_fix);
            }
            text.remove_prefix(n < 0 ? 0 : static_cast<std::size_t>(n));
        }
        if (access_ && !access_->give(file.get())) {
            cannot("preserve the owner and access rules of", target_, errno,
                   "edit it by hand, or run as its owner");
        }
        if (strict_ && !replaceable(file.get())) {
            cannot("preserve the metadata of", target_, ENOTSUP, "move it by hand");
        }
        // Sync before swapping away the old text. A network filesystem can report a lost write
        // only at close.
        if (::fsync(file.get()) != 0 || !file.close()) {
            cannot("write", path(), errno, space_fix);
        }
        if (const auto refused = rename_private(here.dir.get(), unfinished_name, name_.c_str())) {
            cannot("create", path(), refused.value(), space_fix); // another program's is there
        }
        dir_.holds(name_);
    }

    fs::path path() const { return dir_.path() / name_; }

    bool target_unchanged() const {
        const auto here = open();
        if (strict_) {
            return matches_original(open_entry_at(here.parent.get(), name_).get());
        }
        const auto entry = open_entry(here.parent.get(), here.parent.get());
        return entry.link == link_ && FileAccess::read(entry.file.get()) == access_;
    }

    bool source_unchanged(const fs::path& root, const fs::path& source) const {
        return matches_original(open_move_entry(root, source).get());
    }

    bool target_replaceable() const {
        return replaceable(open_entry_at(open().parent.get(), name_).get());
    }

    Swap exchange() {
        const auto here = open();
        const auto refused = swap_names(here.dir.get(), here.parent.get(), name_.c_str());
        if (refused == std::errc::not_supported) {
            return Swap::unsupported;
        }
        if (refused) {
            cannot("replace", target_, refused.value(), replace_fix);
        }
        settle(here.parent.get());
        return Swap::done;
    }

    /// The same by swap_by_link(), for a disk that has no swap. After one that it throws held() is
    /// the staged file, or the other one, which could not go back.
    template <class Proof>
    Swap exchange_by_link(const Proof& is_expected) {
        const auto here = open();
        dir_.holds(staged_name); // till it is done the other one is not ours to remove
        try {
            const auto swapped = swap_by_link(here.dir.get(), here.parent.get(), name_.c_str(),
                                              target_, is_expected);
            dir_.holds(name_);
            settle(here.parent.get());
            return swapped;
        } catch (const core::Error&) {
            struct stat there {};

            if (::fstatat(here.dir.get(), staged_name, &there, AT_SYMLINK_NOFOLLOW) != 0) {
                dir_.holds(name_); // which is the staged one again
            } else if (strict_) {
                keep();
            } else if (::fstatat(here.parent.get(), name_.c_str(), &there, AT_SYMLINK_NOFOLLOW) ==
                       0) {
                // A later save has the place. The two together say that nothing has it (taken_out).
                ::unlinkat(here.dir.get(), staged_name, 0);
            }
            throw;
        }
    }

    /// Puts the file in place where nothing is; false: something is there.
    bool place() {
        const auto here = open();
        if (const auto refused =
                move_new(here.dir.get(), name_.c_str(), here.parent.get(), name_.c_str())) {
            if (refused == std::errc::file_exists) {
                return false;
            }
            if (refused == std::errc::not_supported) {
                cannot_keep(target_);
            }
            cannot("create", target_, refused.value(), space_fix);
        }
        dir_.holds({});
        settle(here.parent.get());
        return true;
    }

    void rename_over() {
        const auto here = open();
        if (::renameat(here.dir.get(), name_.c_str(), here.parent.get(), name_.c_str()) != 0) {
            cannot("replace", target_, errno, replace_fix);
        }
        dir_.holds({});
        settle(here.parent.get());
    }

    bool is_written_to() const { return is_open_for_writing(path()); }

    /// Whether what is held here is the target as it was staged for, with `text`.
    bool holds_original(std::string_view text) const {
        if (strict_) {
            const auto file = open_held();
            return entry_has_text(file.get(), text) && matches_original(file.get());
        }
        return link_text(open().dir.get()) == link_ && has_staged_access() && has_text(text);
    }

    /// Whether what is held here has the access rules the staged file took.
    bool has_staged_access() const {
        const auto file = open_held();
        return FileAccess::read(file.get()) == access_ && (!strict_ || replaceable(file.get()));
    }

    /// Compares as it reads: what is no longer `text` may be endless.
    bool has_text(std::string_view text) const { return entry_has_text(open_held().get(), text); }

    bool retained() const noexcept { return retained_; }

    Held held() const {
        struct stat info {};

        if (::fstatat(open().dir.get(), name_.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
            cannot("inspect", path(), errno, replace_fix);
        }
        return held_of(info);
    }

    void keep() noexcept {
        retained_ = true;
        dir_.keep();
    }

private:
    /// Brings the names of a directory to the disk, before the old text loses its last one. The
    /// new file is in place and whole by now, whatever this comes to: no reason to say it failed.
    static void settle(int directory) { static_cast<void>(::fsync(directory)); }

    StagingDir::Open open() const {
        auto here = dir_.open();
        if (!here.dir.valid()) {
            throw core::IoError("edit::atomic_write",
                                core::path_to_utf8(dir_.path()) + " was replaced while " +
                                    core::path_to_utf8(target_) + " was being written",
                                "check who else writes to this directory, then try again");
        }
        return here;
    }

    /// Where the entry points when it is a symlink.
    std::optional<std::string> link_text(int directory) const {
        std::array<char, PATH_MAX> text{};
        const auto size = ::readlinkat(directory, name_.c_str(), text.data(), text.size());
        return size < 0 ? std::nullopt
                        : std::optional(std::string(text.data(), static_cast<std::size_t>(size)));
    }

    struct Entry {
        std::optional<std::string> link;
        core::UniqueFd file;
    };

    /// A symlink is followed from the target's directory, where it was made,
    /// also once a swap moved it into the staging one.
    Entry open_entry(int directory, int parent) const {
        constexpr int flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC;
        Entry entry{link_text(directory), {}};
        entry.file =
            core::UniqueFd(entry.link ? ::openat(parent, entry.link->c_str(), flags)
                                      : ::openat(directory, name_.c_str(), flags | O_NOFOLLOW));
        return entry;
    }

    core::UniqueFd open_held() const {
        const auto here = open();
        if (strict_) {
            return open_entry_at(here.dir.get(), name_);
        }
        return open_entry(here.dir.get(), here.parent.get()).file;
    }

    bool matches_original(int fd) const {
        return original_ && eligible_entry(fd) == original_ && FileAccess::read(fd) == access_;
    }

    fs::path target_;
    std::string name_;
    StagingDir dir_;
    std::optional<std::string> link_;
    std::optional<FileAccess> access_;
    std::optional<Held> original_;
    bool strict_;
    bool retained_ = false;
};

} // namespace ulsp::edit::detail

#endif // !defined(_WIN32)

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_FILE_POSIX_HPP
