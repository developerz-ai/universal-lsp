// The staged file on Windows (staged_write.hpp).
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP

#if defined(_WIN32)
#include "engine/core/handles.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"
#include "staged_swap.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::edit::detail {

/// Nothing, with the last error set, when it cannot be read.
inline std::optional<BY_HANDLE_FILE_INFORMATION> information(const fs::path& path) {
    const auto file = core::own_handle(::CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || ::GetFileInformationByHandle(file.get(), &info) == 0) {
        return std::nullopt;
    }
    return info;
}

/// Which file `path` is, of a link the link itself; nullopt: none.
inline std::optional<FileId> file_id(const fs::path& path) {
    const auto info = information(path);
    if (!info) {
        return std::nullopt;
    }
    return FileId{info->dwVolumeSerialNumber,
                  std::uint64_t{info->nFileIndexHigh} << 32U | info->nFileIndexLow};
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
    case ERROR_INVALID_FUNCTION: // FAT, exFAT, some shares
    case ERROR_NOT_SUPPORTED:
    case ERROR_CALL_NOT_IMPLEMENTED:
    case ERROR_TOO_MANY_LINKS:
    case ERROR_ACCESS_DENIED:
        return Link::none;
    default:
        cannot("create", to, static_cast<int>(error), space_fix);
    }
}

/// Windows writes a name when it is made, or never says so.
inline void settle_names(const fs::path& /*directory*/) {}

/// A file taken out of its place, into a staging directory beside it: no walk or watch sees it
/// there, and what a crash leaves is known by its name.
class AsideFile {
public:
    /// `tag` says something of what is held, for whoever finds it after a crash.
    AsideFile(const fs::path& path, const std::string& tag)
        : from_(path), dir_(fs::absolute(path).parent_path(), staging_prefix + tag),
          held_(dir_.path() / path.filename()) {}

    const fs::path& path() const noexcept { return held_; }

    std::error_code take() {
        const auto refused = core::move_file(from_, held_);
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
          dir_(fs::absolute(target).parent_path(), staging_prefix + tag),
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
               kept_ ? "its text is in " + held_.string() + ": move it back" : replace_fix);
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
        return {info->dwVolumeSerialNumber,
                std::uint64_t{info->nFileIndexHigh} << 32U | info->nFileIndexLow,
                std::uint64_t{info->nFileSizeHigh} << 32U | info->nFileSizeLow,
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
