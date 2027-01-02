#include "config_recovery.hpp"

#include "config_file.hpp"
#include "config_lease.hpp"
#include "config_staging.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/update/verify.hpp"

#include <memory>
#include <system_error>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

using staging::failed;
using staging::read_regular;

namespace {

/// Of 1.2.0 and before.
constexpr std::string_view old_replacement = "replacement";
constexpr std::string_view old_marker = "staged";

bool there(const fs::path& path) {
    std::error_code error;
    return fs::exists(fs::symlink_status(path, error));
}

core::IoError busy(const fs::path& file, const fs::path& staging) {
    return failed(file, "another operation holds recovery directory " + staging.string());
}

struct Edit {
    std::string operation;
    bool finished;
};

/// The edit of `file` that `staging` is from; nullopt when it is of another config, or
/// all of it is settled.
std::optional<Edit> edit_of(const fs::path& file, const fs::path& staging) {
    const auto own = staging::destination_text(file, {});
    for (const auto mark : {staging::destination, staging::finished}) {
        if (const auto text = read_regular(staging / mark); text && text->starts_with(own)) {
            return Edit{text->substr(own.size()), mark == staging::finished};
        }
    }
    return std::nullopt;
}

/// What the edit of `staging` took from its config's name.
std::optional<fs::path> previous_in(const fs::path& staging) {
    const auto stage = staging::read_stage(staging);
    if (stage) {
        if (auto taken = staging::taken_out(*stage)) {
            return taken;
        }
    }
    if (there(staging / staging::previous) && !(stage && staging::still_staged(*stage))) {
        return staging / staging::previous;
    }
    return std::nullopt;
}

} // namespace

core::Result<std::monostate> recover_config(const fs::path& file, std::string_view installed_sha256,
                                            const fs::path& original, std::string_view operation) {
    std::error_code error;
    if (!fs::is_directory(file.parent_path(), error)) {
        return std::monostate{};
    }
    const auto marker = staging::destination_text(file, operation);
    const auto original_bytes = original.empty() ? std::nullopt : read_regular(original);
    fs::path backup;
    std::unique_ptr<ConfigLease> lease;
    for (const fs::path& path :
         staging::directories(file.parent_path(), staging::directory_prefix)) {
        auto candidate = std::make_unique<ConfigLease>(path / "lease", ConfigLease::Mode::inspect);
        if (candidate->busy()) {
            return core::fail(busy(file, path));
        }
        if (!candidate->trusted() || read_regular(path / staging::destination) != marker) {
            continue;
        }
        if (!candidate->is_free()) {
            return core::fail(busy(file, path));
        }
        const auto previous = path / staging::previous;
        std::error_code previous_error;
        const auto previous_status = fs::symlink_status(previous, previous_error);
        if (previous_error == std::errc::no_such_file_or_directory ||
            !fs::exists(previous_status)) {
            continue;
        }
        if (previous_error || !staging::is_owned(previous)) {
            return core::fail(
                failed(file, "cannot verify ownership and access of " + previous.string()));
        }
        const auto contents = read_regular(previous);
        if (!contents) {
            return core::fail(failed(file, "cannot read the retained file " + previous.string()));
        }
        const auto expected = read_regular(path / staging::expected);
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
    if (backup.empty()) {
        return std::monostate{};
    }
    try {
        core::publish_new(backup, file);
    } catch (const core::IoError& failure) {
        return core::fail(failed(file, failure.problem() + "; retained " + backup.string()));
    }
    const auto dir = backup.parent_path();
    fs::remove(dir / old_marker, error);
    fs::remove(dir / staging::destination, error);
    fs::remove(dir / staging::expected, error);
    fs::remove(backup, error); // The hard-link publication fallback leaves this name.
    fs::remove(dir / old_replacement, error);
    lease.reset();
    fs::remove(dir / "lease", error);
    fs::remove(dir, error);
    return std::monostate{};
}

bool was_published(const fs::path& staging, std::string_view identity) {
    if (identity.empty() || !staging::is_private(staging)) {
        return false;
    }
    if (const auto stage = staging::read_stage(staging)) {
        return stage->identity == identity && !staging::still_staged(*stage);
    }
    const auto replacement = staging / old_replacement;
    const auto read = read_config(replacement);
    if (!read) {
        return false;
    }
    const std::optional<ConfigFile>& staged = read.value();
    if (!staged) {
        return there(staging / old_marker);
    }
    // Ended between the two calls of the hard-link fallback: still a second name.
    std::error_code error;
    return staged->identity == identity && fs::hard_link_count(replacement, error) > 1 && !error;
}

std::string clear_staging(const fs::path& dir, std::string_view operation,
                          const fs::path& retention) {
    std::string notes;
    if (operation.empty()) {
        return notes;
    }
    std::error_code error;
    for (const fs::path& path : staging::directories(dir, staging::name(operation))) {
        // Taken first, so that a cleanup cut short never reads as a publication.
        error = core::move_file(path / staging::stage_mark, path / staging::clearing);
        fs::remove(path / old_marker, error);
        const auto stage = staging::read_stage(path, staging::clearing);
        bool stays = there(path / staging::conflict);
        const auto keep = [&](fs::path captured) {
            if (!stays) {
                if (auto retained = staging::relocate(captured, staging::previous, retention)) {
                    captured = std::move(*retained);
                } else {
                    stays = true;
                }
            }
            notes += "kept a previous configuration from " + dir.string() + " at " +
                     captured.string() + "\n";
        };
        // Still staged, nothing was replaced: `previous` is a second name of the config.
        if (there(path / staging::previous) && !(stage && staging::still_staged(*stage))) {
            keep(path / staging::previous);
        }
        if (stage) {
            const auto taken = staging::taken_out(*stage);
            // With a second name it is `previous`, or the config in its place.
            if (taken && !(fs::hard_link_count(*taken, error) > 1 && !error)) {
                keep(*taken);
            }
        }
        if (stays) {
            fs::remove(path / staging::destination, error);
            fs::remove(path / staging::finished, error);
            continue;
        }
        if (stage && staging::is_private(stage->dir)) {
            fs::remove_all(stage->dir, error);
        }
        fs::remove_all(path, error);
    }
    return notes;
}

std::optional<Leftover> leftover_of(const fs::path& file) {
    std::optional<Leftover> found;
    for (const fs::path& dir :
         staging::directories(file.parent_path(), staging::directory_prefix)) {
        const auto edit = edit_of(file, dir);
        if (!edit || (found && edit->finished)) {
            continue;
        }
        if (auto previous = previous_in(dir)) {
            found = Leftover{std::move(*previous), edit->finished};
            if (!edit->finished) {
                break;
            }
        }
    }
    return found;
}

core::Result<std::string> recover_leftovers(const fs::path& file, const fs::path& retention) {
    std::string report;
    for (const fs::path& dir :
         staging::directories(file.parent_path(), staging::directory_prefix)) {
        const auto edit = edit_of(file, dir);
        if (!edit || edit->operation.empty()) {
            continue;
        }
        if (!there(file) && !edit->finished) {
            if (auto ok = recover_config(file, {}, {}, edit->operation); !ok) {
                return core::fail(ok.error());
            }
            report +=
                there(file) ? "recovered " + file.string() + " from an interrupted edit\n" : "";
        } else if (!ConfigLease(dir / "lease", ConfigLease::Mode::inspect).is_free()) {
            return core::fail(busy(file, dir));
        }
        report += clear_staging(file.parent_path(), edit->operation, retention);
    }
    return report;
}

} // namespace ulsp::install
