#include "config_publication.hpp"

#include "config_file.hpp"
#include "config_lease.hpp"
#include "config_staging.hpp"
#include "edit/staged_file_posix.hpp"
#include "edit/staged_file_win.hpp"
#include "engine/core/move_file.hpp"
#include "engine/update/verify.hpp"

#include <fstream>
#include <random>
#include <system_error>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

using edit::detail::Swap;
using staging::failed;

namespace {

constexpr const char* changed = "changed while ulsp was editing it";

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
    : file_(file), staging_(file.parent_path(), staging::name(operation)),
      backup_(staging_.path() / staging::previous), retention_(std::move(retention)),
      operation_(operation) {
    lease_ = std::make_unique<ConfigLease>(staging_.path() / "lease", ConfigLease::Mode::capture);
    if (!lease_->valid()) {
        throw failed(file_, "could not lock its recovery directory");
    }
    mark(staging::destination, staging::destination_text(file_, operation_));
    if (!bytes) {
        return;
    }
    std::error_code error;
    const bool replaces = fs::exists(fs::symlink_status(file_, error));
    staged_ = std::make_unique<edit::detail::StagedFile>(
        file_, *bytes, replaces ? std::optional<fs::path>(file_) : std::nullopt);
    auto written = read_config(staged_->path());
    if (!written) {
        throw failed(file_, written.error().problem());
    }
    if (auto& staged = written.value()) {
        identity_ = std::move(staged->identity);
    } else {
        throw failed(file_, "its staged configuration is gone");
    }
    mark(staging::stage_mark, staging::Stage{staged_->path().parent_path(), identity_}.text());
}

ConfigPublication::~ConfigPublication() = default;

void ConfigPublication::keep_staging() {
    staging_.keep_contents(true);
    std::error_code error;
    if (staged_ && fs::exists(staged_->path(), error)) { // not published: its evidence
        staged_->keep();
    }
}

void ConfigPublication::mark(std::string_view name, std::string_view text) const {
    std::ofstream out(staging_.path() / name, std::ios::binary);
    out << text;
    out.close();
    if (!out) {
        throw failed(file_,
                     "could not write its recovery journal " + (staging_.path() / name).string());
    }
}

bool ConfigPublication::holds_expected(const fs::path& path) const {
    const auto read = read_config(path);
    if (!read) {
        return false;
    }
    const std::optional<ConfigFile>& found = read.value();
    return found && found->bytes == expected_ &&
           (expected_identity_.empty() || found->identity == expected_identity_);
}

bool ConfigPublication::holds_staged() const {
    const auto read = read_config(staged_->path());
    return read && read.value() && read.value()->identity == identity_;
}

core::Result<std::monostate> ConfigPublication::capture(std::string_view expected,
                                                        std::string_view identity) {
    if (!staging::is_owned(file_)) {
        return core::fail(
            failed(file_, "cannot safely recover the existing owner and access rules"));
    }
    expected_ = expected;
    expected_identity_ = identity;
    capturing_ = true;
    try {
        mark(staging::expected, update::sha256_hex(expected));
    } catch (const core::IoError& failure) {
        return core::fail(failure);
    }
    if (!staged_) {
        return remove_captured();
    }
    if (!holds_expected(file_)) {
        return core::fail(failed(file_, changed));
    }
    return std::monostate{};
}

core::Result<std::monostate> ConfigPublication::remove_captured() {
    if (const auto error = core::move_file(file_, backup_)) {
        return core::fail(
            failed(file_, "could not capture the current configuration (" + error.message() + ")"));
    }
    captured_ = true;
    staging_.keep_contents(true);
    if (!staging::is_owned(backup_) || !holds_expected(backup_)) {
        return rollback(failed(file_, changed));
    }
    return std::monostate{};
}

core::Result<std::monostate> ConfigPublication::finish() {
    auto done = publish();
    return done ? settle() : done;
}

core::Result<std::monostate>
ConfigPublication::publish(const std::function<void()>& before_swap) try {
    std::error_code error;
    if (staged_ && capturing_) {
        return replace_captured(before_swap);
    }
    if (staged_) {
        core::publish_new(staged_->path(), file_);
        // The hard-link fallback leaves the staged name. Its absence is what
        // tells uninstall of the publication (was_published).
        fs::remove(staged_->path(), error);
        return std::monostate{};
    }
    const auto state = fs::symlink_status(file_, error);
    if (fs::exists(state) || (error && error != std::errc::no_such_file_or_directory)) {
        return rollback(failed(file_, "reappeared while ulsp was removing it"));
    }
    return std::monostate{};
} catch (const core::Error& failure) { // the edit layer names its own seam

    return core::fail(failed(file_, failure.problem()));
}

core::Result<std::monostate>
ConfigPublication::replace_captured(const std::function<void()>& before_swap) {
    if (!staged_->target_unchanged() || !holds_expected(file_)) {
        return core::fail(failed(file_, changed));
    }
    if (before_swap) {
        before_swap();
    }
    switch (staged_->exchange()) {
    case Swap::drifted:
        return core::fail(failed(file_, changed));
    case Swap::unsupported:
        return replace_without_swap();
    case Swap::done:
        break;
    }
    const bool as_planned = staged_->holds_original(expected_) && holds_expected(staged_->path());
    if (!as_planned) {
        return put_back();
    }
    keep_taken_out();
    return std::monostate{};
}

/// A filesystem that cannot swap two names: the config is taken out, whatever it is by
/// then, and the staged file gets the name by a link, which takes nobody's. For a moment
/// nothing has the name: recover_config gives it back from `previous`, its second one.
core::Result<std::monostate> ConfigPublication::replace_without_swap() {
    std::error_code error;
    fs::create_hard_link(file_, backup_, error);
    if (error) {
        error.clear();
        fs::copy_file(file_, backup_, error);
        return error ? core::fail(failed(file_, "could not keep its current contents (" +
                                                    error.message() + ")"))
                     : rename_over();
    }
    if (!holds_expected(backup_)) {
        return core::fail(failed(file_, changed));
    }
    bool taken = false;
    const auto is_expected = [&] {
        taken = staged_->holds_original(expected_) && holds_expected(staged_->path());
        return taken;
    };
    auto swapped = Swap::unsupported;
    try {
        swapped = staged_->exchange_by_link(is_expected);
    } catch (const core::Error& failure) {
        if (holds_staged()) {
            return core::fail(failed(file_, failure.problem()));
        }
        keep_taken_out(); // it could not go back
        return conflict(failed(file_, failure.problem()));
    }
    switch (swapped) {
    case Swap::done:
        keep_taken_out();
        return std::monostate{};
    case Swap::unsupported:
        return rename_over();
    case Swap::drifted:
        break;
    }
    if (!taken) {
        return core::fail(failed(file_, changed));
    }
    // A client found no config and wrote one: it is not made from the one before.
    captured_ = true;
    staging_.keep_contents(true);
    return conflict(failed(file_, changed));
}

/// For a disk that gives a file no second name either, as an SMB or sshfs home may be; `previous`
/// holds the config. What the client saves between the last look here and the rename, microseconds
/// later, is lost, and nothing says so: no step there puts the new one in place and keeps what it
/// takes the name from. Refused, nobody could install on such a disk at all.
core::Result<std::monostate> ConfigPublication::rename_over() {
    if (staging::read_regular(backup_) != expected_ || !holds_expected(file_)) {
        return core::fail(failed(file_, changed));
    }
    staged_->rename_over();
    captured_ = true;
    staging_.keep_contents(true);
    return std::monostate{};
}

/// The file held after a swap becomes the backup.
void ConfigPublication::keep_taken_out() {
    std::error_code error; // there is no backup yet
    if (fs::equivalent(staged_->path(), backup_, error)) {
        fs::remove(staged_->path(), error); // a rename leaves two names of one file as they are
    } else if (core::move_file(staged_->path(), backup_)) {
        staged_->keep();
        backup_ = staged_->path();
    }
    captured_ = true;
    staging_.keep_contents(true);
}

/// The file held was saved between the check and the swap, so it goes back. What comes
/// out then is the staged one, unless there was yet another save, which is newer and
/// goes back in turn; the one before it is kept.
core::Result<std::monostate> ConfigPublication::put_back() {
    std::string problem = changed;
    try {
        if (staged_->exchange() == Swap::done) {
            if (holds_staged()) {
                return core::fail(failed(file_, problem));
            }
            static_cast<void>(staged_->exchange());
        }
    } catch (const core::Error& failure) {
        problem += "; " + failure.problem();
    }
    keep_taken_out();
    return conflict(failed(file_, problem));
}

core::Result<std::monostate> ConfigPublication::settle() {
    if (captured_) {
        if (core::move_file(staging_.path() / staging::destination,
                            staging_.path() / staging::finished)) {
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
    fs::remove(staging_.path() / staging::expected, error);
    if (auto retained = staging::relocate(backup_, file_.filename(), retention_)) {
        backup_ = std::move(*retained);
        staging_.keep_contents(false);
    } else { // it stays here, and the caller's report says so
        fs::remove(staging_.path() / staging::finished, error);
    }
}

core::Result<std::monostate> ConfigPublication::rollback(core::IoError failure) {
    try {
        core::publish_new(backup_, file_);
        staging_.keep_contents(false);
        return core::fail(std::move(failure));
    } catch (const core::IoError&) {
        return conflict(std::move(failure));
    }
}

core::Result<std::monostate> ConfigPublication::conflict(core::IoError failure) {
    std::error_code error;
    const auto live = fs::symlink_status(file_, error);
    if (!error && fs::exists(live)) {
        // The live name belongs to the editor. Keep the previous bytes for
        // manual reconciliation without letting a later retry restore them.
        error = core::move_file(staging_.path() / staging::destination,
                                staging_.path() / staging::conflict);
        if (error) {
            failure =
                failed(file_, failure.problem() + "; could not retire the conflicted journal (" +
                                  error.message() + ")");
        }
    }
    return core::fail(core::IoError(
        "install", failure.problem() + "; the captured configuration is at " + backup_.string(),
        "reconcile the captured and current settings by hand"));
}

} // namespace ulsp::install
