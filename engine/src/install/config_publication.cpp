#include "config_publication.hpp"

#include "engine/core/handles.hpp"
#include "engine/core/stdio.hpp"
#include "engine/update/verify.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <random>
#include <utility>
#include <vector>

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
    enum class Mode : std::uint8_t { capture, inspect, client };

    ConfigLease(const fs::path& lock, Mode mode) {
#ifdef _WIN32
        if (mode == Mode::inspect) {
            const HANDLE folder =
                ::CreateFileW(lock.parent_path().c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (folder != INVALID_HANDLE_VALUE) {
                parent_ = core::Handle<void, ::CloseHandle>(folder);
            } else {
                busy_ = ::GetLastError() == ERROR_SHARING_VIOLATION;
            }
            if (!parent_ || !core::owner_controls_recovery(parent_.get(), true)) {
                trusted_ = false;
                return;
            }
        }
        const DWORD disposition = mode == Mode::client    ? OPEN_ALWAYS
                                  : mode == Mode::capture ? CREATE_NEW
                                                          : OPEN_EXISTING;
        handle_ = CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, disposition,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (mode == Mode::client && valid()) {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!::GetFileInformationByHandle(handle_, &info) ||
                (info.dwFileAttributes &
                 (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
                info.nNumberOfLinks != 1) {
                ::CloseHandle(handle_);
                handle_ = INVALID_HANDLE_VALUE;
            }
        }
#else
        const int creation = mode == Mode::client    ? O_CREAT
                             : mode == Mode::capture ? O_CREAT | O_EXCL
                                                     : 0;
        const int flags = O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_RDWR | creation;
        fd_ = core::UniqueFd(::open(lock.c_str(), flags, 0600));
        if (fd_.valid()) {
            struct stat info {};

            if (::fstat(fd_.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
                info.st_uid != ::geteuid() || info.st_nlink != 1 ||
                ::flock(fd_.get(), LOCK_EX | LOCK_NB) != 0) {
                fd_ = core::UniqueFd();
            }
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

    bool trusted() const noexcept { return trusted_; }

    bool busy() const noexcept { return busy_; }

    bool valid() const noexcept {
#ifdef _WIN32
        return handle_ != INVALID_HANDLE_VALUE;
#else
        return fd_.valid();
#endif
    }

private:
    bool trusted_ = true;
    bool busy_ = false;
#ifdef _WIN32
    core::Handle<void, ::CloseHandle> parent_;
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

std::optional<std::string> read_regular(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error)) || error) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    return core::read_stream(in);
}

// Generated hook values are shallow. Treat deeper user values as unrecognized.
yyjson_mut_val* canonical_hook(yyjson_mut_doc* doc, yyjson_val* values, unsigned depth) {
    if (depth == 0) {
        return nullptr;
    }
    if (yyjson_is_obj(values)) {
        std::vector<std::pair<yyjson_val*, yyjson_val*>> fields;
        fields.reserve(yyjson_obj_size(values));
        yyjson_obj_iter it = yyjson_obj_iter_with(values);
        while (auto* key = yyjson_obj_iter_next(&it)) {
            fields.emplace_back(key, yyjson_obj_iter_get_val(key));
        }
        std::ranges::stable_sort(fields, {}, [](const auto& field) {
            return std::string_view(yyjson_get_str(field.first), yyjson_get_len(field.first));
        });
        auto* object = yyjson_mut_obj(doc);
        for (const auto& [key, value] : fields) {
            if (!yyjson_mut_obj_add(object, yyjson_val_mut_copy(doc, key),
                                    canonical_hook(doc, value, depth - 1))) {
                return nullptr;
            }
        }
        return object;
    }
    if (yyjson_is_arr(values)) {
        auto* array = yyjson_mut_arr(doc);
        yyjson_arr_iter it = yyjson_arr_iter_with(values);
        while (auto* value = yyjson_arr_iter_next(&it)) {
            if (!yyjson_mut_arr_append(array, canonical_hook(doc, value, depth - 1))) {
                return nullptr;
            }
        }
        return array;
    }
    return yyjson_val_mut_copy(doc, values);
}

} // namespace

ClientInstallLock::ClientInstallLock(const fs::path& lock, bool dry_run) {
    if (dry_run) {
        return;
    }
    std::error_code error;
    fs::create_directories(lock.parent_path(), error);
    if (error) {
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

std::string hook_digest(std::string_view value) {
    const core::YyjsonDoc doc(
        yyjson_read(value.data(), value.size(),
                    YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS));
    const core::Handle<yyjson_mut_doc, yyjson_mut_doc_free> sorted(doc ? yyjson_mut_doc_new(nullptr)
                                                                       : nullptr);
    auto* root =
        sorted ? canonical_hook(sorted.get(), yyjson_doc_get_root(doc.get()), 32) : nullptr;
    std::size_t length = 0;
    const core::Handle<char, std::free> compact(root ? yyjson_mut_val_write(root, 0, &length)
                                                     : nullptr);
    return update::sha256_hex(compact ? std::string_view(compact.get(), length) : value);
}

ConfigPublication::ConfigPublication(const fs::path& file, std::optional<std::string_view> bytes,
                                     fs::path retention, std::string_view operation)
    : file_(file), staging_(file.parent_path(), ".ulsp-edit-"),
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
    }
}

ConfigPublication::~ConfigPublication() = default;

core::Result<std::monostate> ConfigPublication::capture(std::string_view expected) {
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
    fs::rename(file_, backup_, error);
    if (error) {
        return core::fail(
            failed(file_, "could not capture the current configuration (" + error.message() + ")"));
    }
    captured_ = true;
    staging_.keep_contents(true);
    if (!owned_recovery_file(backup_) || read_regular(backup_) != expected) {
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
    } else if (captured_) {
        std::error_code error;
        const auto state = fs::symlink_status(file_, error);
        if (fs::exists(state) || (error && error != std::errc::no_such_file_or_directory)) {
            return rollback(failed(file_, "reappeared while ulsp was removing it"));
        }
    }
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
    if (!replacement_.empty()) {
        fs::remove(replacement_, error); // no-clobber hard-link fallback
    }
    if (retention_.empty()) {
        return;
    }
    fs::create_directories(retention_, error);
    if (error) {
        return;
    }
    try {
        core::PrivateDir saved(retention_, "config-");
        auto retained = saved.path() / file_.filename();
        fs::rename(backup_, retained, error);
        if (!error) {
            saved.keep_contents(true);
            backup_ = std::move(retained);
            staging_.keep_contents(false);
        }
    } catch (const core::IoError&) {
        // Keep the original capture on its filesystem when relocation fails.
        staging_.keep_contents(true);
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
                fs::rename(staging_.path() / "destination", staging_.path() / "conflict", error);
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
    const auto prefix = fs::path(".ulsp-edit-").native();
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
    fs::remove(dir / "destination", error);
    fs::remove(dir / "expected.sha256", error);
    fs::remove(backup, error); // The hard-link publication fallback leaves this name.
    fs::remove(dir / "replacement", error);
    lease.reset();
    fs::remove(dir / "lease", error);
    fs::remove(dir, error);
    return std::monostate{};
}

} // namespace ulsp::install
