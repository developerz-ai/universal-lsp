#include "config_publication.hpp"

#include "config_file.hpp"
#include "config_lease.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/move_file.hpp"
#include "engine/update/verify.hpp"

#include <fstream>
#include <random>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::install {
namespace fs = std::filesystem;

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

bool owned_recovery_file(const fs::path& path) {
#ifdef _WIN32
    const auto raw = ::CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE) {
        return false;
    }
    const core::Handle<void, ::CloseHandle> file(raw);
    return core::owner_controls_recovery(file.get(), false);
#else
    struct stat info {};

    return ::lstat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == ::geteuid();
#endif
}

/// Opened without following a link; nullopt when absent or not a readable regular file.
std::optional<std::string> read_regular(const fs::path& path) {
    auto read = read_config(path);
    if (!read) {
        return std::nullopt;
    }
    auto& file = read.value();
    return file ? std::optional<std::string>(std::move(file->bytes)) : std::nullopt;
}

/// Present while a missing `replacement` means it was published. Cleaning a
/// staging directory takes the marker first, so a cleanup cut short never reads so.
constexpr std::string_view staged_marker = "staged";

constexpr std::string_view staging_prefix = ".ulsp-edit-";

/// Names the operation from the directory's creation, so an uninstall finds
/// what an interrupted operation left at any point.
std::string staging_name(std::string_view operation) {
    return std::string(staging_prefix) +
           (operation.empty() ? std::string() : std::string(operation) + "-");
}

/// Moves a captured file into its own directory under `retention`; the new
/// path, or nullopt when it must stay where it is (another filesystem).
std::optional<fs::path> relocate(const fs::path& captured, const fs::path& name,
                                 const fs::path& retention) {
    if (core::create_private_directories(retention)) {
        return std::nullopt;
    }
    std::error_code error;
    try {
        core::PrivateDir saved(retention, "config-");
        auto retained = saved.path() / name;
        error = core::move_file(captured, retained);
        if (error) {
            return std::nullopt;
        }
        saved.keep_contents(true);
        return retained;
    } catch (const core::IoError&) {
        return std::nullopt;
    }
}

} // namespace

ClientInstallLock::ClientInstallLock(const fs::path& lock, bool dry_run) {
    if (dry_run) {
        return;
    }
    if (const auto error = core::create_private_directories(lock.parent_path())) {
        throw failed(lock, "cannot prepare the client lock (" + error.message() + ")");
    }
    lease_ = std::make_unique<ConfigLease>(lock, ConfigLease::Mode::client);
    if (!lease_->valid()) {
        throw failed(lock, "cannot lock the client; another install or uninstall may be running");
    }
}

ClientInstallLock::~ClientInstallLock() = default;

std::string config_operation_id() {
    constexpr std::string_view digits = "0123456789abcdef";
    std::random_device random;
    std::string id;
    for (int i = 0; i < 16; ++i) {
        const auto byte = static_cast<unsigned char>(random());
        id += digits[byte >> 4U];
        id += digits[byte & 15U];
    }
    return id;
}

ConfigPublication::ConfigPublication(const fs::path& file, std::optional<std::string_view> bytes,
                                     fs::path retention, std::string_view operation)
    : file_(file), staging_(file.parent_path(), staging_name(operation)),
      backup_(staging_.path() / "previous"), retention_(std::move(retention)),
      operation_(operation) {
    if (bytes) {
        replacement_ = staging_.path() / "replacement";
        std::ofstream out(replacement_, std::ios::binary | std::ios::trunc);
        out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
        out.close();
        if (!out) {
            throw failed(file_, "cannot write staged configuration");
        }
        auto staged = read_config(replacement_);
        if (!staged) {
            throw failed(file_, staged.error().problem());
        }
        if (auto& written = staged.value()) {
            identity_ = std::move(written->identity);
        } else {
            throw failed(file_, "its staged configuration is gone");
        }
        std::ofstream marker(staging_.path() / staged_marker, std::ios::binary);
        marker.close();
        if (!marker) {
            throw failed(file_, "cannot mark its staged configuration");
        }
    }
}

ConfigPublication::~ConfigPublication() = default;

core::Result<std::monostate> ConfigPublication::capture(std::string_view expected,
                                                        std::string_view identity) {
    if (!owned_recovery_file(file_)) {
        return core::fail(
            failed(file_, "cannot safely recover the existing owner and access rules"));
    }
    lease_ = std::make_unique<ConfigLease>(staging_.path() / "lease", ConfigLease::Mode::capture);
    if (!lease_->valid()) {
        return core::fail(failed(file_, "could not lock its recovery directory"));
    }
    // Write both the destination and expected bytes before moving its name.
    {
        std::ofstream original_name(staging_.path() / "destination", std::ios::binary);
        original_name << file_.filename().string() << '\n' << operation_;
        original_name.close();
        if (!original_name) {
            return core::fail(failed(file_, "could not record its recovery destination"));
        }
    }
    {
        std::ofstream digest(staging_.path() / "expected.sha256", std::ios::binary);
        digest << update::sha256_hex(expected);
        digest.close();
        if (!digest) {
            return core::fail(failed(file_, "could not record its recovery digest"));
        }
    }
    std::error_code error;
    error = core::move_file(file_, backup_);
    if (error) {
        return core::fail(
            failed(file_, "could not capture the current configuration (" + error.message() + ")"));
    }
    captured_ = true;
    staging_.keep_contents(true);
    const auto holds_expected = [&] {
        const auto read = read_config(backup_);
        if (!read) {
            return false;
        }
        const std::optional<ConfigFile>& taken = read.value();
        return taken && taken->bytes == expected &&
               (identity.empty() || taken->identity == identity);
    };
    if (!owned_recovery_file(backup_) || !holds_expected()) {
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
    auto done = publish();
    return done ? settle() : done;
}

core::Result<std::monostate> ConfigPublication::publish() {
    if (!replacement_.empty()) {
        try {
            core::publish_new(replacement_, file_);
        } catch (const core::IoError& failure) {
            return rollback(failed(file_, failure.problem()));
        }
        // The hard-link fallback leaves the staged name. Its absence is what
        // tells uninstall of the publication (was_published).
        std::error_code error;
        fs::remove(replacement_, error);
    } else if (captured_) {
        std::error_code error;
        const auto state = fs::symlink_status(file_, error);
        if (fs::exists(state) || (error && error != std::errc::no_such_file_or_directory)) {
            return rollback(failed(file_, "reappeared while ulsp was removing it"));
        }
    }
    return std::monostate{};
}

core::Result<std::monostate> ConfigPublication::settle() {
    if (captured_) {
        std::error_code error;
        fs::remove(staging_.path() / "destination", error);
        if (error) {
            return core::fail(
                failed(file_, "could not finish recovery journal " + staging_.path().string()));
        }
        retain_capture();
    }
    return std::monostate{};
}

void ConfigPublication::retain_capture() {
    // A save through a previously opened descriptor can still reach the
    // captured inode. Keep it linked after publication and report its path.
    std::error_code error;
    fs::remove(staging_.path() / "expected.sha256", error);
    if (retention_.empty()) {
        return;
    }
    if (auto retained = relocate(backup_, file_.filename(), retention_)) {
        backup_ = std::move(*retained);
        staging_.keep_contents(false);
    }
}

core::Result<std::monostate> ConfigPublication::rollback(core::IoError failure) {
    if (captured_) {
        try {
            core::publish_new(backup_, file_);
            staging_.keep_contents(false);
        } catch (const core::IoError&) {
            std::error_code error;
            const auto live = fs::symlink_status(file_, error);
            if (!error && fs::exists(live)) {
                // The live name belongs to the editor. Keep the previous bytes for
                // manual reconciliation without letting a later retry restore them.
                error =
                    core::move_file(staging_.path() / "destination", staging_.path() / "conflict");
                if (error) {
                    failure = failed(file_, failure.problem() +
                                                "; could not retire the conflicted journal (" +
                                                error.message() + ")");
                }
            }
            return core::fail(core::IoError(
                "install",
                failure.problem() + "; the captured configuration is at " + backup_.string(),
                "reconcile the captured and current settings by hand"));
        }
    }
    return core::fail(std::move(failure));
}

core::Result<std::monostate> recover_config(const fs::path& file, std::string_view installed_sha256,
                                            const fs::path& original, std::string_view operation) {
    std::error_code error;
    if (!fs::is_directory(file.parent_path(), error)) {
        return std::monostate{};
    }
    const auto marker = file.filename().string() + '\n' + std::string(operation);
    const auto original_bytes = original.empty() ? std::nullopt : read_regular(original);
    fs::path backup;
    std::unique_ptr<ConfigLease> lease;
    const auto prefix = fs::path(staging_prefix).native();
    for (fs::directory_iterator entry(file.parent_path(), error), end; !error && entry != end;
         entry.increment(error)) {
        const auto& path = entry->path();
        if (!path.filename().native().starts_with(prefix) || !private_storage(path)) {
            continue;
        }
        auto candidate = std::make_unique<ConfigLease>(path / "lease", ConfigLease::Mode::inspect);
        if (candidate->busy()) {
            return core::fail(
                failed(file, "another operation holds recovery directory " + path.string()));
        }
        if (!candidate->trusted() || read_regular(path / "destination") != marker) {
            continue;
        }
        if (!candidate->valid()) {
            return core::fail(
                failed(file, "another operation holds recovery directory " + path.string()));
        }
        const auto previous = path / "previous";
        std::error_code previous_error;
        const auto previous_status = fs::symlink_status(previous, previous_error);
        if (previous_error == std::errc::no_such_file_or_directory ||
            !fs::exists(previous_status)) {
            continue;
        }
        if (previous_error || !owned_recovery_file(previous)) {
            return core::fail(
                failed(file, "cannot verify ownership and access of " + previous.string()));
        }
        const auto contents = read_regular(previous);
        if (!contents) {
            return core::fail(failed(file, "cannot read the retained file " + previous.string()));
        }
        const auto expected = read_regular(path / "expected.sha256");
        const auto digest = update::sha256_hex(*contents);
        const bool matches = expected ? digest == *expected
                                      : digest == installed_sha256 || contents == original_bytes;
        if (!backup.empty() || !matches) {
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
    fs::remove(dir / staged_marker, error);
    fs::remove(dir / "destination", error);
    fs::remove(dir / "expected.sha256", error);
    fs::remove(backup, error); // The hard-link publication fallback leaves this name.
    fs::remove(dir / "replacement", error);
    lease.reset();
    fs::remove(dir / "lease", error);
    fs::remove(dir, error);
    return std::monostate{};
}

bool was_published(const fs::path& staging, std::string_view identity) {
    if (identity.empty() || !private_storage(staging)) {
        return false;
    }
    const auto replacement = staging / "replacement";
    const auto read = read_config(replacement);
    if (!read) {
        return false;
    }
    const std::optional<ConfigFile>& staged = read.value();
    std::error_code error;
    if (!staged) {
        return fs::exists(fs::symlink_status(staging / staged_marker, error));
    }
    // Ended between the two calls of the hard-link fallback: still a second name.
    return staged->identity == identity && fs::hard_link_count(replacement, error) > 1 && !error;
}

std::string clear_staging(const fs::path& dir, std::string_view operation,
                          const fs::path& retention) {
    std::string notes;
    if (operation.empty()) {
        return notes;
    }
    const auto prefix = fs::path(staging_name(operation)).native();
    std::vector<fs::path> left;
    std::error_code error;
    for (fs::directory_iterator entry(dir, error), end; !error && entry != end;
         entry.increment(error)) {
        if (entry->path().filename().native().starts_with(prefix) &&
            private_storage(entry->path())) {
            left.push_back(entry->path());
        }
    }
    for (const auto& path : left) {
        auto captured = path / "previous";
        const bool holds_config = fs::exists(fs::symlink_status(captured, error));
        bool stays = fs::exists(fs::symlink_status(path / "conflict", error));
        if (holds_config && !stays) {
            if (auto retained = relocate(captured, captured.filename(), retention)) {
                captured = std::move(*retained);
            } else {
                stays = true;
            }
        }
        if (holds_config) {
            notes += "kept a previous configuration from " + dir.string() + " at " +
                     captured.string() + "\n";
        }
        if (!stays) {
            fs::remove(path / staged_marker, error);
            fs::remove_all(path, error);
        }
    }
    return notes;
}

} // namespace ulsp::install
