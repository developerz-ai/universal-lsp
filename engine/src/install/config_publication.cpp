#include "config_publication.hpp"

#include "engine/core/stdio.hpp"
#include "engine/update/verify.hpp"

#include <fstream>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::install {
namespace fs = std::filesystem;

class ConfigLease {
public:
    ConfigLease(const fs::path& lock, bool create) {
#ifdef _WIN32
        handle_ = CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              create ? CREATE_NEW : OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
#else
        const int flags = O_CLOEXEC | O_NOFOLLOW | O_RDWR | (create ? O_CREAT | O_EXCL : 0);
        fd_ = core::UniqueFd(::open(lock.c_str(), flags, 0600));
        if (fd_.valid() && ::flock(fd_.get(), LOCK_EX | LOCK_NB) != 0) {
            fd_ = core::UniqueFd();
        }
#endif
    }

    ~ConfigLease() {
#ifdef _WIN32
        if (valid()) {
            CloseHandle(handle_);
        }
#endif
    }

    ConfigLease(const ConfigLease&) = delete;
    ConfigLease& operator=(const ConfigLease&) = delete;

    bool valid() const noexcept {
#ifdef _WIN32
        return handle_ != INVALID_HANDLE_VALUE;
#else
        return fd_.valid();
#endif
    }

private:
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    core::UniqueFd fd_;
#endif
};

namespace {

core::IoError failed(const fs::path& file, const std::string& problem) {
    return {"install", file.string() + ": " + problem, "check the file and retry"};
}

bool private_storage(const fs::path& path) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
#else
    struct stat info {};

    return ::lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) &&
           info.st_uid == ::geteuid() && (info.st_mode & 0077) == 0;
#endif
}

std::optional<std::string> read_regular(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error)) || error) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    return core::read_stream(in);
}

} // namespace

ConfigPublication::ConfigPublication(const fs::path& file, std::optional<std::string_view> bytes)
    : file_(file), staging_(file.parent_path(), ".ulsp-edit-"),
      backup_(staging_.path() / "previous") {
    if (bytes) {
        replacement_ = staging_.path() / "replacement";
        std::ofstream out(replacement_, std::ios::binary | std::ios::trunc);
        out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
        out.close();
        if (!out) {
            throw failed(file_, "cannot write staged configuration");
        }
    }
}

ConfigPublication::~ConfigPublication() = default;

core::Result<std::monostate> ConfigPublication::capture(std::string_view expected) {
    lease_ = std::make_unique<ConfigLease>(staging_.path() / "lease", true);
    if (!lease_->valid()) {
        return core::fail(failed(file_, "could not lock its recovery directory"));
    }
    // Keep the destination identifiable even if the process stops while its
    // name is vacant. Only the captured file is needed for recovery.
    {
        std::ofstream original_name(staging_.path() / "destination", std::ios::binary);
        original_name << file_.filename().string() << '\n';
        original_name.close();
        if (!original_name) {
            return core::fail(failed(file_, "could not record its recovery destination"));
        }
    }
    std::error_code error;
    fs::rename(file_, backup_, error);
    if (error) {
        return core::fail(
            failed(file_, "could not capture the current configuration (" + error.message() + ")"));
    }
    captured_ = true;
    staging_.keep_contents(true);
    if (read_regular(backup_) != expected) {
        return rollback(failed(file_, "changed while ulsp was editing it"));
    }
    if (!replacement_.empty()) {
        try {
            core::copy_file_access(replacement_, backup_);
        } catch (const core::IoError& failure) {
            return rollback(failed(file_, failure.problem()));
        }
    }
    return std::monostate{};
}

core::Result<std::monostate> ConfigPublication::finish() {
    if (!replacement_.empty()) {
        try {
            core::publish_new(replacement_, file_);
        } catch (const core::IoError& failure) {
            return rollback(failed(file_, failure.problem()));
        }
    }
    if (captured_) {
        std::error_code error;
        fs::remove(staging_.path() / "destination", error);
        if (error) {
            return core::fail(
                failed(file_, "could not finish recovery journal " + staging_.path().string()));
        }
    }
    staging_.keep_contents(false);
    return std::monostate{};
}

core::Result<std::monostate> ConfigPublication::rollback(core::IoError failure) {
    if (captured_) {
        try {
            core::publish_new(backup_, file_);
            staging_.keep_contents(false);
        } catch (const core::IoError&) {
            return core::fail(core::IoError(
                "install",
                failure.problem() + "; the captured configuration is at " + backup_.string(),
                "reconcile the captured and current settings by hand"));
        }
    }
    return core::fail(std::move(failure));
}

core::Result<std::monostate> recover_config(const fs::path& file, std::string_view installed_sha256,
                                            const fs::path& original) {
    std::error_code error;
    if (!fs::is_directory(file.parent_path(), error)) {
        return std::monostate{};
    }
    const auto marker = file.filename().string() + '\n';
    const auto original_bytes = original.empty() ? std::nullopt : read_regular(original);
    fs::path backup;
    std::unique_ptr<ConfigLease> lease;
    const auto prefix = fs::path(".ulsp-edit-").native();
    for (fs::directory_iterator entry(file.parent_path(), error), end; !error && entry != end;
         entry.increment(error)) {
        const auto& path = entry->path();
        if (!path.filename().native().starts_with(prefix) || !private_storage(path) ||
            read_regular(path / "destination") != marker) {
            continue;
        }
        auto candidate = std::make_unique<ConfigLease>(path / "lease", false);
        if (!candidate->valid()) {
            return core::fail(
                failed(file, "another operation holds recovery directory " + path.string()));
        }
        const auto previous = path / "previous";
        const auto contents = read_regular(previous);
        if (!contents) {
            continue;
        }
        if (!backup.empty() ||
            (update::sha256_hex(*contents) != installed_sha256 && contents != original_bytes)) {
            return core::fail(
                failed(file, "review its captured configuration at " + previous.string()));
        }
        backup = previous;
        lease = std::move(candidate);
    }
    if (error) {
        return core::fail(
            failed(file, "could not inspect its recovery directory (" + error.message() + ")"));
    }
    if (backup.empty()) {
        return std::monostate{};
    }
    try {
        core::publish_new(backup, file);
    } catch (const core::IoError& failure) {
        return core::fail(failed(file, failure.problem() + "; retained " + backup.string()));
    }
    const auto dir = backup.parent_path();
    fs::remove(dir / "destination", error);
    fs::remove(backup, error); // The hard-link publication fallback leaves this name.
    fs::remove(dir / "replacement", error);
    lease.reset();
    fs::remove(dir / "lease", error);
    fs::remove(dir, error);
    return std::monostate{};
}

} // namespace ulsp::install
