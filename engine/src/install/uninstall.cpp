// Reverses an install (engine/install/installer.hpp says by which rules).
#include "config_publication.hpp"
#include "config_recovery.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/install/diff.hpp"
#include "engine/install/installer.hpp"
#include "file_edit.hpp"
#include "install_steps.hpp"

#include <system_error>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

/// What uninstall does with one config.
struct Removal {
    std::string note;                  // for the user, when the config is left alone
    std::optional<std::string> target; // the new contents
    bool remove = false;               // delete the file instead
    bool partial = false;              // only the entry goes: the rest changed
};

core::Result<Removal> plan_removal(const RecordEntry& entry, const FileEdit* edit,
                                   const ConfigFile& live, const fs::path& saved_original) {
    const std::string file = entry.file.string();
    const bool published = is_published(entry, live);
    const bool exact = is_as_installed(entry, live);
    Removal out;
    if (published && exact && !entry.existed) {
        out.remove = true;
        return out;
    }
    auto original = entry.existed ? read_config(saved_original)
                                  : core::Result<std::optional<ConfigFile>>(std::nullopt);
    if (!original) {
        return core::fail(original.error());
    }
    if (published && exact && entry.existed) {
        auto& saved = original.value();
        if (!saved) {
            return core::fail(io_error(saved_original, "the saved original is missing"));
        }
        out.target = std::move(saved->bytes);
        return out;
    }
    if (edit == nullptr) {
        out.note = "left " + file + " unchanged: remove its ulsp entry by hand\n";
        return out;
    }
    const std::string digest = recorded_digest(entry, *edit, original.value());
    const auto owner = entry_owner(*edit, live.bytes, digest);
    if (!published) {
        // Another process may have written the same entry: say so, touch nothing.
        if (owner && owner.value() == EntryOwner::ours) {
            out.note = unproven(entry.file, entry_name(*edit));
        }
        return out;
    }
    if (!owner) {
        return core::fail(io_error(entry.file, owner.error().problem()));
    }
    if (owner.value() == EntryOwner::other) {
        out.note = digest.empty() ? unproven(entry.file, entry_name(*edit))
                                  : file + ": " + entry_name(*edit) +
                                        " changed since install; left unchanged: remove the "
                                        "ulsp entry from it by hand\n";
        return out;
    }
    if (owner.value() == EntryOwner::ours) {
        auto stripped = remove_entry(*edit, live.bytes, entry.created_container);
        if (!stripped) {
            return core::fail(io_error(entry.file, stripped.error().problem()));
        }
        out.target = std::move(stripped).value();
        out.partial = true;
    }
    return out;
}

/// Without a record nothing proves an entry is ulsp's: name it, change nothing.
std::string unrecorded_entries(const ClientPlan& plan) {
    std::string notes;
    for (const FileEdit& edit : plan.edits) {
        const auto read = read_config(edit.file);
        if (!read) {
            notes += "left " + edit.file.string() + " unchanged: " + read.error().problem() + "\n";
            continue;
        }
        const std::optional<ConfigFile>& live = read.value();
        const auto found = entry_text(edit, live ? live->bytes : "");
        if (!found) {
            continue;
        }
        const std::optional<std::string>& entry = found.value();
        const auto* json = std::get_if<JsonEdit>(&edit.edit);
        const auto* hook = json == nullptr ? nullptr : std::get_if<RawJson>(&json->value);
        // Any other hook list is the user's own, and no news.
        if (entry && (hook == nullptr || value_digest(*entry) == value_digest(hook->text))) {
            notes += unproven(edit.file, entry_name(edit));
        }
    }
    return notes;
}

} // namespace

core::Result<std::string> uninstall_client(const ClientPlan& plan, const fs::path& records,
                                           bool dry_run, const InstallObserver& at) try {
    const ClientInstallLock lease(
        records.parent_path() / (records.filename().string() + "-locks") / plan.client, dry_run);
    const fs::path dir = records / plan.client;
    core::Result<std::vector<RecordEntry>> loaded = load_record(dir);
    if (!loaded) {
        return core::fail(loaded.error());
    }
    const std::vector<RecordEntry> entries = std::move(loaded).value();
    const fs::path recoveries = records.parent_path() / "recoveries";
    std::string report;
    std::string notes = entries.empty() ? unrecorded_entries(plan) : "";
    std::string done;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const fs::path original = original_path(dir, i);
        const auto read = dry_run ? open_config(entries[i].file, at)
                                  : open_or_recover(entries[i], i, dir, done, at);
        if (!read) {
            return core::fail(read.error());
        }
        const std::optional<ConfigFile>& current = read.value();
        if (!current) {
            continue; // already gone
        }
        const ConfigFile& live = *current;
        const RecordEntry entry = held_by(entries[i], live);
        const auto planned = plan_removal(entry, edit_for(plan, entry.file), live, original);
        if (!planned) {
            return core::fail(planned.error());
        }
        const Removal& removal = planned.value();
        notes += removal.note;
        if (!removal.remove && (!removal.target || *removal.target == live.bytes)) {
            continue;
        }
        report += unified_diff(entry.file.string(), live.bytes, removal.target.value_or(""));
        if (dry_run) {
            continue;
        }
        ConfigPublication publication(
            entry.file,
            removal.target ? std::optional<std::string_view>(*removal.target) : std::nullopt,
            recoveries, entry.operation);
        notify(at, InstallStep::staged, entry.file);
        if (auto ok = publication.capture(live.bytes, live.identity); !ok) {
            return core::fail(ok.error());
        }
        notify(at, InstallStep::captured, entry.file);
        if (auto ok = publication.publish(); !ok) {
            return core::fail(ok.error());
        }
        notify(at, InstallStep::published, entry.file);
        if (auto ok = publication.settle(); !ok) {
            return core::fail(ok.error());
        }
        notify(at, InstallStep::settled, entry.file);
        const std::string file = entry.file.string();
        done += "kept the previous " + file + " at " + publication.backup().string() + "\n" +
                (removal.remove    ? "removed " + file + ": install had made it\n"
                 : removal.partial ? file + " changed since install: removed only the ulsp entry\n"
                                   : "restored " + file + "\n");
    }
    if (dry_run) {
        return report + notes + "dry run: nothing written\n";
    }
    std::error_code error;
    for (const RecordEntry& entry : entries) {
        done += clear_staging(entry.file.parent_path(), entry.operation, recoveries);
    }
    for (const RecordEntry& entry : entries) {
        for (const CreatedDir& created : entry.created_dirs) {
            if (same_file(created.identity, directory_identity(created.path))) {
                remove_empty_directory(created.path);
            }
        }
    }
    fs::remove_all(dir, error);
    if (done.empty()) {
        return notes + "ulsp was not installed for " + plan.client + "\n";
    }
    return done + notes;
} catch (const core::IoError& error) {

    return core::fail(error);
}

} // namespace ulsp::install
