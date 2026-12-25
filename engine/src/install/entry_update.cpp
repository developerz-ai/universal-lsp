#include "entry_update.hpp"

#include "config_publication.hpp"
#include "config_recovery.hpp"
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
    // A config the user changed elsewhere is never again the one install wrote:
    // no whole-file digest, so neither uninstall nor a later update can take the
    // file as ours, even when its bytes come back to what a first install wrote.
    out.installed_sha256 = as_installed ? update::sha256_hex(target.value()) : std::string();
    out.target = std::move(target).value();
    return out;
}

/// What an update finds, before it writes anything.
struct Preflight {
    std::vector<RecordEntry> entries;
    std::vector<std::optional<ConfigFile>> lives;
    std::vector<Update> updates;
    std::string report; // what recovering a config did
    std::string diffs;
    std::string notes;
    std::string unfinished; // an install that did not finish: what to tell the user
    bool interrupted = false;
    bool outdated = false;
};

/// Every config planned, the first failure an error: what `update_entries` acts on
/// and `has_outdated_entry` answers from, so the advice never offers an update that
/// would stop. With `recover`, a config an interrupted publication took is put back
/// first; without, nothing is written.
core::Result<Preflight> preflight(const ClientPlan& plan, const fs::path& dir, bool recover,
                                  const InstallObserver& at) {
    auto loaded = load_record(dir);
    if (!loaded) {
        return core::fail(loaded.error());
    }
    Preflight p;
    p.entries = std::move(loaded).value();
    p.lives.resize(p.entries.size());
    p.updates.resize(p.entries.size());
    for (std::size_t i = 0; i < p.entries.size(); ++i) {
        auto read = recover ? open_or_recover(p.entries[i], i, dir, p.report, at)
                            : open_config(p.entries[i].file, at);
        if (!read) {
            return core::fail(read.error());
        }
        const std::optional<ConfigFile>& slot = p.lives[i] = std::move(read).value();
        if (!slot) {
            p.notes.append(p.entries[i].file.string()).append(" is gone: its ulsp entry too\n");
            continue;
        }
        const ConfigFile& live = *slot;
        RecordEntry held = held_by(p.entries[i], live);
        if (!is_published(held, live)) {
            p.unfinished =
                "an install for " + plan.client + " did not finish (record: " + dir.string() + ")";
            return p;
        }
        p.interrupted = p.interrupted || p.entries[i].previous || !p.entries[i].applied;
        held.applied = true;
        p.entries[i] = std::move(held);
        const FileEdit* edit = edit_for(plan, p.entries[i].file);
        if (edit == nullptr) {
            continue; // an entry this plan does not write, as another version's
        }
        auto planned = plan_update(p.entries[i], *edit, live, original_path(dir, i));
        if (!planned) {
            return core::fail(planned.error());
        }
        p.updates[i] = std::move(planned).value();
        p.notes += p.updates[i].note;
        if (const auto& target = p.updates[i].target) {
            p.outdated = true;
            p.diffs += unified_diff(p.entries[i].file.string(), live.bytes, *target);
        }
    }
    return p;
}

/// Records the generation each config holds when an update was interrupted, then
/// clears the staging it left: the record first, as what is cleared is its evidence.
core::Result<std::monostate> settle(Preflight& p, const fs::path& dir, const fs::path& recoveries,
                                    const InstallObserver& at) {
    const fs::path record = dir / "record.json";
    if (p.interrupted) {
        if (auto ok = write_file(record, record_json(p.entries)); !ok) {
            return core::fail(ok.error());
        }
        notify(at, InstallStep::recorded, record);
    }
    for (RecordEntry& entry : p.entries) {
        p.report += clear_staging(entry.file.parent_path(), entry.operation, recoveries);
        entry.staging.clear();
    }
    return std::monostate{};
}

} // namespace

core::Result<std::string> settle_entries(std::string_view client, const fs::path& dir,
                                         const fs::path& recoveries, const InstallObserver& at) {
    ClientPlan nothing; // settles; plans no update
    nothing.client = client;
    auto checked = preflight(nothing, dir, true, at);
    if (!checked) {
        return core::fail(checked.error());
    }
    Preflight& p = checked.value();
    if (!p.unfinished.empty()) {
        return p.report + p.unfinished + "; left as it is\n";
    }
    if (auto ok = settle(p, dir, recoveries, at); !ok) {
        return core::fail(ok.error());
    }
    return p.report;
}

core::Result<std::string> update_entries(const ClientPlan& plan, const fs::path& dir,
                                         const fs::path& recoveries, bool dry_run,
                                         const InstallObserver& at) {
    const std::string reinstall = "`ulsp uninstall --client " + plan.client + "`, then `ulsp " +
                                  "install --client " + plan.client + "`";
    auto checked = preflight(plan, dir, !dry_run, at);
    if (!checked) {
        return core::fail(checked.error());
    }
    Preflight& p = checked.value();
    std::vector<RecordEntry>& entries = p.entries;
    std::string& report = p.report;
    std::string& notes = p.notes;
    if (!p.unfinished.empty()) {
        return report + p.unfinished + "; run " + reinstall + "\n";
    }
    if (dry_run) {
        return p.diffs + notes + "dry run: nothing written\n";
    }
    if (auto ok = settle(p, dir, recoveries, at); !ok) {
        return core::fail(ok.error());
    }
    const fs::path record = dir / "record.json";
    const auto operation = config_operation_id();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::optional<std::string>& target = p.updates[i].target;
        if (!target) {
            continue;
        }
        RecordEntry& entry = entries[i];
        entry.previous = Generation{entry.installed_sha256, entry.entry_sha256, entry.identity};
        entry.installed_sha256 = p.updates[i].installed_sha256;
        entry.entry_sha256 = p.updates[i].entry_sha256;
        entry.applied = false;
        if (entry.operation.empty()) { // a v0.2 record
            entry.operation = operation;
        }
        const std::string retry = "run `ulsp install --client " + plan.client + "` again to finish";
        try {
            if (auto ok =
                    publish_entry(entries, i, *target, p.lives[i], record, recoveries, report, at);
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
    if (p.outdated) {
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
    const auto checked = preflight(plan, dir, false, {});
    if (!checked) {
        return core::fail(checked.error());
    }
    return checked.value().unfinished.empty() && checked.value().outdated;
}

} // namespace ulsp::install
