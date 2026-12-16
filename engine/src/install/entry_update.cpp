#include "entry_update.hpp"

#include "config_publication.hpp"
#include "engine/install/diff.hpp"
#include "engine/update/verify.hpp"
#include "file_edit.hpp"
#include "install_steps.hpp"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

/// What an update does with one config.
struct Update {
    std::string note;                  // for the user, when the config is left alone
    std::optional<std::string> target; // the new contents
    /// The record's fields for them.
    std::string installed_sha256;
    std::string entry_sha256;
};

/// `entry`: the edit `live` holds (held_by).
core::Result<Update> plan_update(const RecordEntry& entry, const FileEdit& edit,
                                 const ConfigFile& live, const fs::path& saved_original) {
    auto original = entry.existed ? read_config(saved_original)
                                  : core::Result<std::optional<ConfigFile>>(std::nullopt);
    if (!original) {
        return core::fail(original.error());
    }
    const std::optional<ConfigFile>& saved = original.value();
    if (entry.existed && !saved) {
        return core::fail(io_error(saved_original, "the saved original is missing"));
    }
    Update out;
    const bool as_installed = is_as_installed(entry, live);
    if (!as_installed) {
        const std::string digest = recorded_digest(entry, edit, saved);
        const auto owner = entry_owner(edit, live.bytes, digest);
        if (!owner) {
            return core::fail(io_error(entry.file, owner.error().problem()));
        }
        if (owner.value() != EntryOwner::ours) {
            out.note = "left " + entry.file.string() + " unchanged: its " + entry_name(edit) +
                       (owner.value() == EntryOwner::absent ? " is gone"
                        : digest.empty() ? " has no record that ulsp install wrote it"
                                         : " changed since install") +
                       "; edit it by hand, or remove it and reinstall\n";
            return out;
        }
    }
    auto target = replace_entry(edit, live.bytes);
    if (as_installed) {
        // What a first install writes today: uninstall then restores the original.
        target = apply_edit(edit, saved ? saved->bytes : "");
    }
    if (!target) {
        return core::fail(io_error(entry.file, target.error().problem()));
    }
    const auto written = entry_text(edit, target.value());
    if (!written) {
        return core::fail(io_error(entry.file, written.error().problem()));
    }
    const std::optional<std::string>& text = written.value();
    const auto now = entry_text(edit, live.bytes);
    if (!now) {
        return core::fail(io_error(entry.file, now.error().problem()));
    }
    const std::optional<std::string>& before = now.value();
    if (!before || !text) {
        return core::fail(io_error(entry.file, "cannot find its ulsp entry"));
    }
    if (entry_digest(edit, *before) == entry_digest(edit, *text)) {
        return out; // up to date, at most laid out differently
    }
    out.entry_sha256 = entry_digest(edit, *text);
    // A config the user changed elsewhere never counts as the one install wrote:
    // restoring the original over it would lose their change. The old digest stays.
    out.installed_sha256 =
        as_installed ? update::sha256_hex(target.value()) : entry.installed_sha256;
    out.target = std::move(target).value();
    return out;
}

} // namespace

core::Result<std::string> update_entries(const ClientPlan& plan, const fs::path& dir,
                                         const fs::path& recoveries, bool dry_run,
                                         const InstallObserver& at) {
    const std::string reinstall = "`ulsp uninstall --client " + plan.client + "`, then `ulsp " +
                                  "install --client " + plan.client + "`";
    auto loaded = load_record(dir);
    if (!loaded) {
        return core::fail(loaded.error());
    }
    std::vector<RecordEntry> entries = std::move(loaded).value();
    std::vector<std::optional<ConfigFile>> lives(entries.size());
    std::vector<Update> updates(entries.size());
    std::string report;
    std::string diffs;
    std::string notes;
    bool interrupted = false;
    bool outdated = false;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        auto read = dry_run ? open_config(entries[i].file, at)
                            : open_or_recover(entries[i], i, dir, report, at);
        if (!read) {
            return core::fail(read.error());
        }
        lives[i] = std::move(read).value();
        if (!lives[i]) {
            notes.append(entries[i].file.string()).append(" is gone: its ulsp entry too\n");
            continue;
        }
        const ConfigFile& live = *lives[i];
        RecordEntry held = held_by(entries[i], live);
        if (!is_published(held, live)) {
            report.append("an install for ").append(plan.client);
            report.append(" did not finish (record: ").append(dir.string());
            return report.append("); run ").append(reinstall).append("\n");
        }
        interrupted = interrupted || entries[i].previous || !entries[i].applied;
        held.applied = true;
        entries[i] = std::move(held);
        const FileEdit* edit = edit_for(plan, entries[i].file);
        if (edit == nullptr) {
            continue; // an entry this plan does not write, as another version's
        }
        auto planned = plan_update(entries[i], *edit, live, original_path(dir, i));
        if (!planned) {
            return core::fail(planned.error());
        }
        updates[i] = std::move(planned).value();
        notes += updates[i].note;
        if (const auto& target = updates[i].target) {
            outdated = true;
            diffs += unified_diff(entries[i].file.string(), live.bytes, *target);
        }
    }
    if (dry_run) {
        return diffs + notes + "dry run: nothing written\n";
    }
    const fs::path record = dir / "record.json";
    if (interrupted) { // the record first: what is cleared next is its evidence
        if (auto ok = write_file(record, record_json(entries)); !ok) {
            return core::fail(ok.error());
        }
        notify(at, InstallStep::recorded, record);
    }
    for (RecordEntry& entry : entries) {
        report += clear_staging(entry.file.parent_path(), entry.operation, recoveries);
        entry.staging.clear();
    }
    const auto operation = config_operation_id();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!updates[i].target) {
            continue;
        }
        RecordEntry& entry = entries[i];
        entry.previous = Generation{entry.installed_sha256, entry.entry_sha256, entry.identity};
        entry.installed_sha256 = updates[i].installed_sha256;
        entry.entry_sha256 = updates[i].entry_sha256;
        entry.applied = false;
        if (entry.operation.empty()) { // a v0.2 record
            entry.operation = operation;
        }
        const std::string retry = "run `ulsp install --client " + plan.client + "` again to finish";
        try {
            if (auto ok = publish_entry(entries, i, *updates[i].target, lives[i], record,
                                        recoveries, report, at);
                !ok) {
                return core::fail(core::IoError("install", ok.error().problem(), retry));
            }
        } catch (const core::IoError& refused) { // the config's directory cannot be staged in
            return core::fail(
                core::IoError("install", refused.problem(), refused.fix() + ", then " + retry));
        }
        notify(at, InstallStep::settled, entry.file);
        report += "updated " + entry.file.string() + "\n";
    }
    if (outdated) {
        return report + notes + "next: " + plan.next_steps + "\n";
    }
    for (const FileEdit& edit : plan.edits) {
        if (std::ranges::find(entries, edit.file, &RecordEntry::file) == entries.end()) {
            notes +=
                "not installed: " + edit.file.string() + "; to add it, run " + reinstall + "\n";
        }
    }
    return report + notes + "ulsp is already installed for " + plan.client +
           " (record: " + dir.string() + "); `ulsp uninstall --client " + plan.client +
           "` first to reinstall\n";
}

core::Result<bool> has_outdated_entry(const ClientPlan& plan, const fs::path& dir) {
    const auto loaded = load_record(dir);
    if (!loaded) {
        return core::fail(loaded.error());
    }
    const std::vector<RecordEntry>& entries = loaded.value();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const FileEdit* edit = edit_for(plan, entries[i].file);
        const auto read = read_config(entries[i].file);
        if (edit == nullptr || !read) {
            continue;
        }
        const std::optional<ConfigFile>& current = read.value();
        if (!current) {
            continue;
        }
        const ConfigFile& live = *current;
        const RecordEntry held = held_by(entries[i], live);
        if (!is_published(held, live)) {
            continue;
        }
        const auto planned = plan_update(held, *edit, live, original_path(dir, i));
        if (planned && planned.value().target) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::install
