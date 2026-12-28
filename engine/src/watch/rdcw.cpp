// Windows: one recursive ReadDirectoryChangesW on the root, overlapped, with
// `poll` waiting on its event. A notification never says whether the entry
// was a directory; the workspace stats each path and treats a directory, or a
// vanished path, as a subtree. ERROR_NOTIFY_ENUM_DIR (or a zero-byte
// completion) means the buffer overflowed: everything is rescanned.
// Compiled only on _WIN32 (engine/CMakeLists.txt); the guard leaves an empty
// unit for CI's clang-tidy, which lists every tracked source on Linux.
#if defined(_WIN32)
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/utf8.hpp"
#include "engine/watch/vcs_state.hpp"
#include "engine/watch/watcher.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::watch {
namespace {

constexpr DWORD buffer_bytes = 64 * 1024; // the cap for network shares
constexpr DWORD notify_filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE |
                                FILE_NOTIFY_CHANGE_CREATION;

std::string last_error() {
    return std::system_category().message(static_cast<int>(GetLastError()));
}

std::string utf8_path(const wchar_t* name, std::size_t chars) {
    std::string path = core::utf8::from_utf16(std::wstring_view(name, chars));
    std::ranges::replace(path, '\\', '/');
    return path;
}

class RdcwWatcher final : public Watcher {
public:
    explicit RdcwWatcher(const std::filesystem::path& root)
        : buffer_(buffer_bytes / sizeof(DWORD)) {
        dir_ = core::own_handle(
            CreateFileW(root.c_str(), FILE_LIST_DIRECTORY,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr));
        if (!dir_) {
            throw core::IoError("watch::rdcw",
                                "cannot open '" + root.string() + "': " + last_error(),
                                "check the workspace root exists and is readable");
        }
        changed_ = core::own_handle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!changed_) {
            throw core::IoError("watch::rdcw", "CreateEventW failed: " + last_error(),
                                "the process is out of handles");
        }
        overlapped_.hEvent = changed_.get();
        issue(); // may throw: the handles are members, so they close
    }

    ~RdcwWatcher() override {
        CancelIoEx(dir_.get(), &overlapped_);
        DWORD bytes = 0;
        // Only then is the kernel done with buffer_.
        GetOverlappedResult(dir_.get(), &overlapped_, &bytes, TRUE);
    }

    AddResult add_directory(std::string_view /*dir*/) override { return AddResult::ok; }

    void poll(std::chrono::milliseconds timeout, std::vector<WatchEvent>& out) override {
        // A request is complete with the first change. What comes after it the kernel keeps and
        // gives to the next request, all of it: with two, no change from before this call is left.
        if (take(timeout, out)) {
            take(std::chrono::milliseconds(0), out);
        }
    }

private:
    /// What the request brought, if it is complete within `timeout`, and the next request.
    bool take(std::chrono::milliseconds timeout, std::vector<WatchEvent>& out) {
        if (WaitForSingleObject(overlapped_.hEvent, static_cast<DWORD>(timeout.count())) !=
            WAIT_OBJECT_0) {
            return false;
        }
        DWORD bytes = 0;
        const BOOL ok = GetOverlappedResult(dir_.get(), &overlapped_, &bytes, FALSE);
        if (!ok && GetLastError() != ERROR_NOTIFY_ENUM_DIR) {
            throw core::IoError("watch::rdcw", "ReadDirectoryChangesW failed: " + last_error(),
                                "the root was removed or unmounted; reopen the workspace");
        }
        if (!ok || bytes == 0) {
            out.push_back({WatchEvent::Kind::overflow, {}});
        } else {
            parse(bytes, out);
        }
        ResetEvent(overlapped_.hEvent);
        issue();
        return true;
    }

    void issue() {
        if (!ReadDirectoryChangesW(dir_.get(), buffer_.data(), buffer_bytes, TRUE, notify_filter,
                                   nullptr, &overlapped_, nullptr)) {
            throw core::IoError("watch::rdcw", "ReadDirectoryChangesW failed: " + last_error(),
                                "the root was removed or unmounted; reopen the workspace");
        }
    }

    void parse(DWORD bytes, std::vector<WatchEvent>& out) const {
        const auto* base = reinterpret_cast<const std::byte*>(buffer_.data());
        for (DWORD offset = 0; offset < bytes;) {
            FILE_NOTIFY_INFORMATION info{};
            std::memcpy(&info, base + offset, sizeof info - sizeof info.FileName);
            const auto* name = reinterpret_cast<const wchar_t*>(
                base + offset + offsetof(FILE_NOTIFY_INFORMATION, FileName));
            std::string path = utf8_path(name, info.FileNameLength / sizeof(wchar_t));
            if (!in_vcs_dir(path)) {
                out.push_back({WatchEvent::Kind::path, std::move(path)});
            } else if (vcs_rewrites_tree(path)) {
                out.push_back({WatchEvent::Kind::subtree, {}});
            }
            if (info.NextEntryOffset == 0) {
                break;
            }
            offset += info.NextEntryOffset;
        }
    }

    core::WinHandle dir_;
    core::WinHandle changed_; // overlapped_.hEvent
    OVERLAPPED overlapped_{};
    std::vector<DWORD> buffer_; // DWORD-aligned, as the API requires
};

} // namespace

std::unique_ptr<Watcher> make_native_watcher(const std::filesystem::path& root) {
    return std::make_unique<RdcwWatcher>(root);
}

} // namespace ulsp::watch

#endif // defined(_WIN32)
