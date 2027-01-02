// The staged file on Windows (staged_write.hpp).
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP

#if defined(_WIN32)
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/private_dir.hpp"
#include "staged_swap.hpp"
#include "staging_record.hpp"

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
inline constexpr DWORD share_entry = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

inline core::WinHandle opened(const fs::path& path, DWORD access, DWORD sharing = share_entry) {
    constexpr DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    return core::own_handle(
        ::CreateFileW(path.c_str(), access, sharing, nullptr, OPEN_EXISTING, flags, nullptr));
}

std::optional<BY_HANDLE_FILE_INFORMATION> information(const fs::path& path);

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

/// The same with its size and when it was last written; nullopt, with the last error set: none.
inline std::optional<Held> held_at(const fs::path& path) {
    const auto info = information(path);
    if (!info) {
        return std::nullopt;
    }
    const auto id = file_id(path).value_or(FileId{});
    return Held{id[1], id[2], std::uint64_t{info->nFileSizeHigh} << 32U | info->nFileSizeLow,
                info->ftLastWriteTime.dwHighDateTime, info->ftLastWriteTime.dwLowDateTime};
}

/// Whether a process that has the file `path` open may still write to it. Of a file that is out of
/// its place nobody gets a new handle, so a no stays one.
inline bool is_open_for_writing(const fs::path& path) {
    const auto alone = core::own_handle(
        ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    return !alone && ::GetLastError() == ERROR_SHARING_VIOLATION;
}

/// Whether another name than `path` leads to the file too.
inline bool has_other_name(const fs::path& path) {
    const auto info = information(path);
    return info && info->nNumberOfLinks > 1;
}

/// Refuses a file that is marked read-only, and says so: a system call would name no more than the
/// access it was denied.
inline void require_writable(const fs::path& path) {
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
        cannot("write", path, ERROR_FILE_READ_ONLY, writable_fix);
    }
}

/// `dir`, held where it is: while it is open so, nobody renames it or a directory on the way to it,
/// and none becomes a link. Throws IoError where it is not reached from `root` by directories
/// alone.
inline core::WinHandle hold_dir(const fs::path& root, const fs::path& dir) {
    core::WinHandle held;
    const auto refused = core::when_free([&]() -> std::error_code {
        held = core::own_handle(
            ::CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        return held ? std::error_code{}
                    : std::error_code{static_cast<int>(::GetLastError()), std::system_category()};
    });
    if (refused) {
        cannot("enter", dir, refused.value(), way_fix);
    }
    require_beneath(root, dir / "entry");
    return held;
}

/// Makes the directory `path`. std::errc::file_exists: something has the name.
inline std::error_code make_dir(const fs::path& root, const fs::path& path, Made whose) {
    const auto in = hold_dir(root, path.parent_path());
    const auto rules =
        whose == Made::own ? core::owner_only_descriptor(true) : core::WinLocal(nullptr);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), rules.get(), FALSE};
    if (::CreateDirectoryW(path.c_str(), rules ? &attributes : nullptr) != 0) {
        return {};
    }
    return {static_cast<int>(::GetLastError()), std::system_category()};
}

/// Gives the new directory `to` the owner and the list of the old one, `from`, as it would have
/// them after a rename. An error: this account cannot.
inline std::error_code give_access(const fs::path& root, const fs::path& from, const fs::path& to) {
    const auto old_dir = hold_dir(root, from);
    const auto new_dir = hold_dir(root, to);
    try {
        core::copy_directory_access(to, from);
        return {};
    } catch (const core::Error&) {
        return {static_cast<int>(ERROR_ACCESS_DENIED), std::system_category()};
    }
}

/// Removes the directory `path` if nothing is in it.
inline std::error_code remove_dir(const fs::path& root, const fs::path& path) {
    try {
        const auto in = hold_dir(root, path.parent_path());
        if (::RemoveDirectoryW(path.c_str()) != 0) {
            return {};
        }
        return {static_cast<int>(::GetLastError()), std::system_category()};
    } catch (const core::Error&) { // it is not where it was
        return std::make_error_code(std::errc::not_a_directory);
    }
}

/// A directory has a list, and no mode.
inline std::error_code set_mode(const fs::path& /*root*/, const fs::path& /*dir*/, fs::perms) {
    return {};
}

std::optional<std::string> file_security(const fs::path& path);

inline bool has_access_of(const fs::path& file, const fs::path& other) {
    const auto first = file_security(file);
    return first && first == file_security(other);
}

inline bool replaceable(const fs::path& path) {
    const auto handle = opened(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!handle || !::GetFileInformationByHandle(handle.get(), &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & ~(FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NORMAL)) != 0) {
        return false;
    }
    WIN32_FIND_STREAM_DATA stream{};
    const auto find = ::FindFirstStreamW(path.c_str(), FindStreamInfoStandard, &stream, 0);
    if (find == INVALID_HANDLE_VALUE) {
        return false;
    }
    const core::Handle<void, ::FindClose> streams(find);
    const bool unnamed = std::wstring_view(stream.cStreamName) == L"::$DATA";
    const bool extra = ::FindNextStreamW(streams.get(), &stream) != 0;
    return unnamed && !extra && ::GetLastError() == ERROR_HANDLE_EOF && file_security(path);
}

inline void require_replaceable(const fs::path& root, const fs::path& path) {
    const auto parent = hold_dir(root, path.parent_path());
    if (!replaceable(path)) {
        throw core::IoError("edit::move_files",
                            core::path_to_utf8(path) +
                                " has another link or metadata that cannot be preserved",
                            "move it without changing its bytes or edit it by hand");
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

/// The same for two paths below `root`.
inline std::error_code move_new(const fs::path& root, const fs::path& from, const fs::path& to) {
    try {
        const auto old_dir = hold_dir(root, from.parent_path());
        const auto new_dir = hold_dir(root, to.parent_path());
        return move_new(from, to);
    } catch (const core::Error&) { // one of them is not where it was
        return std::make_error_code(std::errc::not_a_directory);
    }
}

/// The same again: it is one step there, of a name that everybody sees too.
inline std::error_code rename_new(const fs::path& root, const fs::path& from, const fs::path& to) {
    return move_new(root, from, to);
}

/// Windows renames without replacing on every disk, so a file always can go back.
inline std::error_code put_back_refused(const fs::path& /*root*/, const fs::path& /*dir*/) {
    return {};
}

/// Gives the file at `from` the name `to` as well, both below `root`. Throws IoError where no other
/// way is better.
inline Link link_new(const fs::path& root, const fs::path& from, const fs::path& to) {
    const auto old_dir = hold_dir(root, from.parent_path());
    const auto new_dir = hold_dir(root, to.parent_path());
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

/// Nothing: only to take the name away says there whether that is allowed, and of a file that
/// somebody has open it is not for now, which keeps no move from being made. It is told afterwards.
inline std::error_code leave_refused(const fs::path& /*path*/) {
    return {};
}

/// Windows writes a name when it is made, or never says so.
inline void settle_names(const fs::path& /*directory*/) {}

/// `path`, once it is known to be reached from `root` by directories alone (require_beneath).
inline const fs::path& checked(const fs::path& root, const fs::path& path) {
    require_beneath(root, path);
    return path;
}

/// How the staging directory of `file` is called, but for the random end. Windows makes none whose
/// path is longer than 247 characters: then `tag`, its record, stays out. What a crash leaves there
/// is kept and named, and a move that is stopped is not gone on with by itself.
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
    /// `path` is below `root`, and `tag` its record (staging_record.hpp), for whoever finds it
    /// after a crash.
    AsideFile(const fs::path& root, const fs::path& path, const std::string& tag)
        : from_(checked(root, path)),
          dir_(fs::absolute(path).parent_path(), staging_name(fs::absolute(path), tag)),
          held_(dir_.path() / path.filename()) {
        in_hand_.emplace(core::path_to_utf8(dir_.path().filename()));
        require_beneath(root, path); // and stays there: its directory is held open
    }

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
    std::optional<InHand> in_hand_; // gone after the directory
    core::PrivateDir dir_;
    fs::path held_;
};

/// In an owner-only directory beside the target, which has room for two names:
/// the file held here, and the free one that a swap moves the target's file to.
/// `original` is the file whose access rules it takes, none for a new one. `tag` as for AsideFile.
/// Below `root`, if there is one, the target is reached by directories alone.
class StagedFile {
public:
    StagedFile(const fs::path& target, std::string_view text,
               const std::optional<fs::path>& original, const std::string& tag = {},
               const fs::path& root = {}, bool strict = false)
        : target_(checked(root, target)), link_(fs::is_symlink(target)),
          dir_(fs::absolute(target).parent_path(), staging_name(fs::absolute(target), tag)),
          held_(dir_.path() / staged_name), free_(dir_.path() / replaced_name) {
        in_hand_.emplace(core::path_to_utf8(dir_.path().filename()));
        require_beneath(root, target); // and stays there: its directory is held open
        const auto unfinished = dir_.path() / unfinished_name;
        core::NewFile out(unfinished);
        out.write(text);
        out.sync(); // before the swap takes the old text away
        out.close();
        if (original) {
            const auto parent =
                strict ? hold_dir(root, original->parent_path()) : core::WinHandle{};
            constexpr DWORD sharing = FILE_SHARE_READ | FILE_SHARE_WRITE;
            const auto source =
                strict ? opened(*original, FILE_READ_ATTRIBUTES, sharing) : core::WinHandle{};
            if (strict) {
                original_ = file_id(*original);
                access_ = file_security(*original);
                if (!source || !original_ || !access_ || !replaceable(*original)) {
                    cannot("preserve the links or metadata of", *original, ERROR_ACCESS_DENIED,
                           "move it without changing its bytes");
                }
            }
            core::copy_file_access(unfinished, *original);
            if (strict && !preserved(unfinished)) {
                cannot("preserve the owner and access rules of", *original, ERROR_ACCESS_DENIED,
                       "move it without changing its bytes");
            }
        }
        if (const auto refused = move_new(unfinished, held_)) {
            cannot("create", held_, refused.value(), space_fix);
        }
    }

    const fs::path& path() const noexcept { return held_; }

    /// Whether the target still is the kind of file it was. Not its access
    /// rules: ReplaceFile gives the new file those the old one has by then.
    bool target_unchanged() const {
        return original_ ? matches(target_) : fs::is_symlink(target_) == link_;
    }

    bool target_replaceable() const { return target_unchanged(); }

    bool source_unchanged(const fs::path& root, const fs::path& source) const {
        const auto parent = hold_dir(root, source.parent_path());
        return matches(source);
    }

    template <class Proof>
    static Swap exchange_by_link(const Proof& /*is_expected*/) {
        return Swap::unsupported;
    }

    Swap exchange() {
        if (original_) {
            return exchange_strict();
        }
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

    bool is_written_to() const { return is_open_for_writing(held_); }

    bool has_text(std::string_view text) const {
        const auto file = core::MappedFile::open(held_);
        return file && file.value().view() == text;
    }

    bool holds_original(std::string_view text) const {
        return has_text(text) && (!original_ || matches(held_));
    }

    /// ReplaceFile gives what it puts in place the rules of the file there, so
    /// changed ones are never only on the file held here.
    bool has_staged_access() const { return !original_ || preserved(held_); }

    Held held() const {
        const auto held = held_at(held_);
        if (!held) {
            cannot("inspect", held_, static_cast<int>(::GetLastError()), replace_fix);
        }
        return *held;
    }

    void keep() noexcept {
        kept_ = true;
        dir_.keep_contents(true);
    }

    bool retained() const noexcept { return kept_; }

private:
    fs::path target_;
    bool link_;
    std::optional<InHand> in_hand_; // gone after the directory
    core::PrivateDir dir_;
    fs::path held_;
    fs::path free_;
    bool kept_ = false;
    std::optional<FileId> original_;
    std::optional<std::string> access_;

    Swap exchange_strict();
    bool preserved(const fs::path& path) const;
    bool matches(const fs::path& path) const;
};

} // namespace ulsp::edit::detail

#endif // defined(_WIN32)

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_FILE_WIN_HPP
