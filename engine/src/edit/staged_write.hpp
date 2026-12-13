// One file's replacement, staged complete beside it and then published with one
// rename. Private to engine/src/edit.
//
// Publishing over a file that another program saved meanwhile must not lose
// that save. Where the system can swap two names (Linux, macOS, NTFS), the file
// that comes out is compared with the one the edit was planned on, and goes
// back when it differs. Two windows remain. A filesystem without a swap has
// the moment between the last check and the rename. Everywhere, a program that
// opened the file before the swap and writes into it afterwards, in place,
// writes into the old file.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/edit/text_edit.hpp"
#include "workspace/read_text.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <fstream>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <random>
#if defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

namespace ulsp::edit::detail {

namespace fs = std::filesystem;

[[noreturn]] inline void cannot(const std::string& what, const fs::path& path, int error,
                                const std::string& fix) {
    throw core::IoError(
        "edit::atomic_write",
        "cannot " + what + " " + path.string() + ": " + std::system_category().message(error), fix);
}

inline constexpr const char* space_fix = "check the directory is writable and the disk has space";
inline constexpr const char* replace_fix = "check the file is writable";

/// The staged file: created here under a fresh name, never adopted, and removed
/// on destruction unless it was published or `keep` was asked for (RAII).
#if defined(_WIN32)
/// In an owner-only directory beside the target, which has room for two names:
/// the file held here, and the free one that a swap moves the target's file to.
class StagedFile {
public:
    StagedFile(const fs::path& target, std::string_view text, bool /*replaces*/)
        : dir_(fs::absolute(target).parent_path(), ".ulsp-tmp-"), held_(dir_.path() / "new"),
          free_(dir_.path() / "old") {
        std::ofstream out(held_, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            cannot("write", held_, static_cast<int>(::GetLastError()), space_fix);
        }
    }

    const fs::path& path() const noexcept { return held_; }

    void require_ours() const {} // nobody else can open the directory

    /// Swaps the file here with `target`. False when the filesystem cannot.
    bool exchange(const fs::path& target) {
        if (fs::is_symlink(target)) {
            return false; // ReplaceFile would write through it
        }
        if (::ReplaceFileW(target.c_str(), held_.c_str(), free_.c_str(), 0, nullptr, nullptr) !=
            0) {
            std::swap(held_, free_);
            return true;
        }
        const DWORD error = ::GetLastError();
        if (error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 &&
            ::MoveFileExW(free_.c_str(), target.c_str(), 0) == 0) {
            std::swap(held_, free_); // the target's own file: `keep` names it
            keep();
        }
        if (error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION) {
            return false;
        }
        cannot("replace", target, static_cast<int>(error),
               kept_ ? "its text is in " + held_.string() + ": move it back" : replace_fix);
    }

    void published() noexcept {} // the directory goes with whatever is left in it

    void keep() noexcept {
        kept_ = true;
        dir_.keep_contents(true);
    }

private:
    core::PrivateDir dir_;
    fs::path held_;
    fs::path free_;
    bool kept_ = false;
};
#else
/// Beside the target, owner-only when it replaces a file: that file's access
/// rules are copied once the text is complete. Not in a PrivateDir, which
/// refuses a directory that a shared group may write: one a team edits.
class StagedFile {
public:
    StagedFile(const fs::path& target, std::string_view text, bool replaces) {
        core::UniqueFd file = create(target, replaces ? 0600 : 0666);
        try {
            struct stat made {};

            if (::fstat(file.get(), &made) != 0) {
                cannot("inspect", path_, errno, space_fix);
            }
            device_ = made.st_dev;
            inode_ = made.st_ino;
            if (replaces) {
                core::drop_inherited_access(path_);
            }
            while (!text.empty()) {
                const auto n = ::write(file.get(), text.data(), text.size());
                if (n < 0 && errno != EINTR) {
                    cannot("write", path_, errno, space_fix);
                }
                text.remove_prefix(n < 0 ? 0 : static_cast<std::size_t>(n));
            }
            // A network filesystem may report a lost write only here.
            if (!file.close()) {
                cannot("write", path_, errno, space_fix);
            }
        } catch (...) {
            remove();
            throw;
        }
    }

    ~StagedFile() { remove(); }

    StagedFile(const StagedFile&) = delete;
    StagedFile& operator=(const StagedFile&) = delete;
    StagedFile(StagedFile&&) = delete;
    StagedFile& operator=(StagedFile&&) = delete;

    const fs::path& path() const noexcept { return path_; }

    /// Throws when the name no longer is the file created here: in a directory
    /// others may write, somebody put their own in its place.
    void require_ours() const {
        struct stat now {};

        if (::lstat(path_.c_str(), &now) != 0 || now.st_dev != device_ || now.st_ino != inode_) {
            throw core::IoError("edit::atomic_write",
                                path_.string() + " was replaced while it was being written",
                                "check who else writes to this directory, then try again");
        }
    }

    /// Swaps the file here with `target`. False when the filesystem cannot.
    bool exchange(const fs::path& target) {
#if defined(__linux__)
        if (::syscall(SYS_renameat2, AT_FDCWD, path_.c_str(), AT_FDCWD, target.c_str(),
                      RENAME_EXCHANGE) == 0) {
            return true;
        }
#elif defined(__APPLE__)
        if (::renamex_np(path_.c_str(), target.c_str(), RENAME_SWAP) == 0) {
            return true;
        }
#else
        errno = ENOSYS;
#endif
        if (errno == ENOSYS || errno == EINVAL || errno == ENOTSUP) {
            return false;
        }
        cannot("replace", target, errno, replace_fix);
    }

    /// The name is gone, or someone else's: cleanup must not touch it.
    void published() noexcept { path_.clear(); }

    void keep() noexcept { kept_ = true; }

private:
    core::UniqueFd create(const fs::path& target, mode_t mode) {
        std::random_device random;
        constexpr int attempts = 16;
        for (int i = 0; i < attempts; ++i) {
            fs::path name = target.string() + ".ulsp-tmp-" + std::to_string(random());
            core::UniqueFd file(
                ::open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode));
            if (file.valid()) {
                path_ = std::move(name);
                return file;
            }
            if (errno != EEXIST || i + 1 == attempts) {
                cannot("create", name, errno, space_fix);
            }
        }
        return {}; // not reached
    }

    void remove() noexcept {
        if (!kept_ && !path_.empty()) {
            ::unlink(path_.c_str());
        }
    }

    fs::path path_;
    dev_t device_ = 0;
    ino_t inode_ = 0;
    bool kept_ = false;
};
#endif

/// A replacement complete beside its file, access rules included: everything
/// that can be refused has been.
class StagedWrite {
public:
    StagedWrite(const fs::path& path, std::string_view text) : path_(path) {
        std::error_code ec;
        // The file whose access rules the new one takes: a symlink's target.
        const fs::path original = fs::canonical(path, ec);
        const bool replaces = !ec;
        if (ec && ec != std::errc::no_such_file_or_directory) {
            cannot("inspect", path, ec.value(), "check the file and its directory are accessible");
        }
        staged_ = std::make_unique<StagedFile>(path, text, replaces);
        if (replaces) {
            staged_->require_ours();
            core::copy_file_access(staged_->path(), original);
        }
    }

    /// Replaces whatever is there.
    void publish() {
        staged_->require_ours();
        std::error_code ec;
        fs::rename(staged_->path(), path_, ec);
        if (ec) {
            cannot("replace", path_, ec.value(), replace_fix);
        }
        staged_->published();
    }

    /// Replaces the file, which must still hold `before`, by the staged `after`.
    /// False when it does not: the newer text is then (still) in place.
    /// `fault` runs between the last check and the replacement.
    bool publish_over(std::string_view before, std::string_view after, const ReplaceFault& fault) {
        if (workspace::read_text_if_exists(path_) != before) {
            return false;
        }
        if (fault) {
            fault(path_);
        }
        staged_->require_ours();
        if (!staged_->exchange(path_)) {
            publish();
            return true;
        }
        try {
            std::optional<std::string> out = displaced();
            if (out == before) {
                staged_.reset(); // the old file
                return true;
            }
            // Saved since the check: that file goes back. What then comes out is
            // `after`, or a newer save still, which goes back in turn.
            std::optional<std::string> expected(after);
            for (;;) {
                const bool swapped = staged_->exchange(path_);
                std::optional<std::string> placed = std::exchange(out, displaced());
                if (!swapped || !out) {
                    throw core::IoError("edit::atomic_write",
                                        "cannot put back what was saved in " + path_.string(),
                                        replace_fix);
                }
                if (out == expected) {
                    staged_.reset();
                    return false;
                }
                expected = std::move(placed);
            }
        } catch (const core::IoError& e) {
            staged_->keep(); // it may be the only copy of somebody's save
            throw core::IoError("edit::atomic_write",
                                e.problem() + "; a copy is kept in " + staged_->path().string(),
                                "compare the two, then remove the copy");
        }
    }

private:
    /// The text of the file the last swap took out; none when it is not a file
    /// that can be read, and so not the one that was checked.
    std::optional<std::string> displaced() const {
        const auto file = core::MappedFile::open(staged_->path());
        return file ? std::optional(std::string(file.value().view())) : std::nullopt;
    }

    fs::path path_;
    std::unique_ptr<StagedFile> staged_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP
