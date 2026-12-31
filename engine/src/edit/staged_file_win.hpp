// The staged file on Windows (staged_write.hpp).
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP

#if defined(_WIN32)
#include "engine/core/handles.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/private_dir.hpp"
#include "staged_swap.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::edit::detail {

/// The entry itself, whatever else has it open; empty, with the last error set, when it refuses.
inline core::WinHandle opened(const fs::path& path, DWORD access) {
    return core::own_handle(::CreateFileW(
        path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}

/// Nothing, with the last error set, when it cannot be read.
inline std::optional<BY_HANDLE_FILE_INFORMATION> information(const fs::path& path) {
    const auto file = opened(path, FILE_READ_ATTRIBUTES);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || ::GetFileInformationByHandle(file.get(), &info) == 0) {
        return std::nullopt;
    }
    return info;
}

/// Which file `path` is, of a link the link itself; nullopt: none, or its file system does not say.
inline std::optional<FileId> file_id(const fs::path& path) {
    const auto file = opened(path, FILE_READ_ATTRIBUTES);
    if (!file) {
        return std::nullopt;
    }
    FileId out{};
    FILE_ID_INFO whole{};
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandleEx(file.get(), FileIdInfo, &whole, sizeof(whole)) != 0) {
        out[0] = whole.VolumeSerialNumber;
        static_assert(sizeof(whole.FileId.Identifier) == 2 * sizeof(out[1]));
        std::memcpy(&out[1], whole.FileId.Identifier, sizeof(whole.FileId.Identifier));
    } else if (::GetFileInformationByHandle(file.get(), &info) != 0) { // FAT, some shares
        out = {info.dwVolumeSerialNumber,
               std::uint64_t{info.nFileIndexHigh} << 32U | info.nFileIndexLow, 0};
    }
    // All files have one of these numbers where none is known: two would be taken for one.
    constexpr auto all = ~std::uint64_t{0};
    const bool none = out[1] == 0 && out[2] == 0;
    const bool unknown = out[1] == all && (out[2] == 0 || out[2] == all);
    return none || unknown ? std::nullopt : std::optional(out);
}

/// Whether another name than `path` leads to the file too.
inline bool has_other_name(const fs::path& path) {
    const auto info = information(path);
    return info && info->nNumberOfLinks > 1;
}

/// Whose staging directory it is, by its name.
inline long own_process() {
    return static_cast<long>(::GetCurrentProcessId());
}

inline bool runs(long process) {
    const auto held =
        core::own_handle(::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(process)));
    return held ? ::WaitForSingleObject(held.get(), 0) == WAIT_TIMEOUT
                : ::GetLastError() == ERROR_ACCESS_DENIED;
}

/// Refuses a file that is marked read-only, and says so: a system call would name no more than the
/// access it was denied.
inline void require_writable(const fs::path& path) {
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
        cannot("write", path, ERROR_FILE_READ_ONLY, writable_fix);
    }
}

/// Moves a file to where nothing may be; Windows says that something is by one of two errors.
inline std::error_code move_new(const fs::path& from, const fs::path& to) {
    return core::when_free([&]() -> std::error_code {
        if (::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0) {
            return {};
        }
        return {static_cast<int>(::GetLastError()), std::system_category()};
    });
}

/// Why the file at `path` could not be renamed now: somebody has it open and lets nobody.
inline std::error_code rename_refused(const fs::path& path) {
    return core::when_free([&]() -> std::error_code {
        return opened(path, DELETE)
                   ? std::error_code{}
                   : std::error_code{static_cast<int>(::GetLastError()), std::system_category()};
    });
}

/// Gives the file at `from` the name `to` as well. Throws IoError where no other way is better.
inline Link link_new(const fs::path& from, const fs::path& to) {
    if (::CreateHardLinkW(to.c_str(), from.c_str(), nullptr) != 0) {
        return Link::made;
    }
    switch (const DWORD error = ::GetLastError()) {
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
        return Link::taken;
    case ERROR_NOT_SAME_DEVICE:
        return Link::across;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_WRITE_PROTECT:
    case ERROR_DISK_FULL:
    case ERROR_INVALID_NAME:
    case ERROR_FILENAME_EXCED_RANGE:
        cannot("create", to, static_cast<int>(error), space_fix);
    default: // no links on FAT, some shares and in OneDrive's directories, each by its own error
        return Link::none;
    }
}

/// Windows writes a name when it is made, or never says so.
inline void settle_names(const fs::path& /*directory*/) {}

/// How the staging directory of `file` is called, but for the random end. Windows makes none whose
/// path is longer than 247 characters: then `tag`, which only says what a crash has left, stays
/// out.
inline std::string staging_name(const fs::path& file, const std::string& tag) {
    constexpr std::size_t longest_dir = 247;
    constexpr std::size_t longest_file = 259;
    constexpr std::size_t random = 10;
    std::error_code ec;
    const auto in = fs::canonical(file.parent_path(), ec); // `RUNNER~1` is longer than it looks
    const auto dir = (ec ? file.parent_path() : in).native().size() + 1 +
                     std::string_view(staging_prefix).size() + tag.size() + random;
    const auto held = dir + 1 + std::max(file.filename().native().size(), std::size_t{3}); // "old"
    return staging_prefix + (dir <= longest_dir && held <= longest_file ? tag : std::string{});
}

/// A file taken out of its place, into a staging directory beside it: no walk or watch sees it
/// there, and what a crash leaves is known by its name.
class AsideFile {
public:
    /// `tag` says something of what is held, for whoever finds it after a crash.
    AsideFile(const fs::path& path, const std::string& tag)
        : from_(path),
          dir_(fs::absolute(path).parent_path(), staging_name(fs::absolute(path), tag)),
          held_(dir_.path() / path.filename()) {}

    const fs::path& path() const noexcept { return held_; }

    /// `wait`: for a second, where somebody has it open.
    std::error_code take(bool wait) {
        const auto refused = wait ? core::move_file(from_, held_) : once();
        dir_.keep_contents(!refused); // its end is not to take a file along that nobody has read
        return refused;
    }

    /// Whether it is gone for good.
    bool remove() {
        std::error_code refused;
        const bool gone = fs::remove(held_, refused) || !refused;
        dir_.keep_contents(!gone);
        return gone;
    }

    /// Back to its place, unless something else is there: then it stays here.
    bool put_back() {
        const bool back = !move_new(held_, from_);
        dir_.keep_contents(!back);
        return back;
    }

private:
    std::error_code once() const {
        return ::MoveFileExW(from_.c_str(), held_.c_str(), 0) != 0
                   ? std::error_code{}
                   : std::error_code{static_cast<int>(::GetLastError()), std::system_category()};
    }

    fs::path from_;
    core::PrivateDir dir_;
    fs::path held_;
};

/// In an owner-only directory beside the target, which has room for two names:
/// the file held here, and the free one that a swap moves the target's file to.
/// `original` is the file whose access rules it takes, none for a new one. `tag` as for AsideFile.
class StagedFile {
public:
    StagedFile(const fs::path& target, std::string_view text,
               const std::optional<fs::path>& original, const std::string& tag = {})
        : target_(target), link_(fs::is_symlink(target)),
          dir_(fs::absolute(target).parent_path(), staging_name(fs::absolute(target), tag)),
          held_(dir_.path() / "new"), free_(dir_.path() / replaced_name) {
        core::NewFile out(held_);
        out.write(text);
        out.sync(); // before the swap takes the old text away
        out.close();
        if (original) {
            core::copy_file_access(held_, *original);
        }
    }

    const fs::path& path() const noexcept { return held_; }

    /// Whether the target still is the kind of file it was. Not its access
    /// rules: ReplaceFile gives the new file those the old one has by then.
    bool target_unchanged() const { return fs::is_symlink(target_) == link_; }

    Swap exchange() {
        if (!target_unchanged()) {
            return Swap::drifted;
        }
        if (link_) {
            return Swap::unsupported; // ReplaceFile would write through it
        }
        if (::ReplaceFileW(target_.c_str(), held_.c_str(), free_.c_str(), 0, nullptr, nullptr) !=
            0) {
            std::swap(held_, free_);
            return Swap::done;
        }
        const DWORD error = ::GetLastError();
        if (error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 &&
            ::MoveFileExW(free_.c_str(), target_.c_str(), 0) == 0) {
            std::swap(held_, free_); // the target's own file: `keep` names it
            keep();
        }
        if (error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION) {
            return Swap::unsupported;
        }
        cannot("replace", target_, static_cast<int>(error),
               kept_ ? "its text is in " + core::path_to_utf8(held_) + ": move it back"
                     : replace_fix);
    }

    /// Puts the file in place where nothing is; false: something is there.
    bool place() {
        if (const auto refused = move_new(held_, target_)) {
            if (refused.value() == ERROR_ALREADY_EXISTS || refused.value() == ERROR_FILE_EXISTS) {
                return false;
            }
            cannot("create", target_, refused.value(), space_fix);
        }
        return true;
    }

    void rename_over() {
        if (const auto ec = core::move_file(held_, target_)) {
            cannot("replace", target_, ec.value(), replace_fix);
        }
    }

    bool has_text(std::string_view text) const {
        const auto file = core::MappedFile::open(held_);
        return file && file.value().view() == text;
    }

    bool holds_original(std::string_view text) const { return has_text(text); }

    /// ReplaceFile gives what it puts in place the rules of the file there, so
    /// changed ones are never only on the file held here.
    bool has_staged_access() const { return true; }

    Held held() const {
        const auto info = information(held_);
        if (!info) {
            cannot("inspect", held_, static_cast<int>(::GetLastError()), replace_fix);
        }
        const auto id = file_id(held_).value_or(FileId{});
        return {id[1], id[2], std::uint64_t{info->nFileSizeHigh} << 32U | info->nFileSizeLow,
                info->ftLastWriteTime.dwHighDateTime, info->ftLastWriteTime.dwLowDateTime};
    }

    void keep() noexcept {
        kept_ = true;
        dir_.keep_contents(true);
    }

private:
    fs::path target_;
    bool link_;
    core::PrivateDir dir_;
    fs::path held_;
    fs::path free_;
    bool kept_ = false;
};

} // namespace ulsp::edit::detail

#endif // defined(_WIN32)

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP
