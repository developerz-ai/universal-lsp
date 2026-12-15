#include "engine/install/installer.hpp"

#include "config_file.hpp"
#include "config_publication.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/install/diff.hpp"
#include "engine/update/verify.hpp"
#include "file_edit.hpp"
#include "install_record.hpp"
#include "outdated.hpp"

#include <algorithm>
#include <fstream>
#include <optional>
#include <system_error>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

core::IoError io_error(const fs::path& path, const std::string& problem) {
    return core::IoError("install", path.string() + ": " + problem,
                         "check the file's permissions; nothing else was changed");
}

void notify(const InstallObserver& at, InstallStep step, const fs::path& file) {
    if (at) {
        at(step, file);
    }
}

core::Result<std::optional<ConfigFile>> open_config(const fs::path& file,
                                                    const InstallObserver& at) {
    return read_config(file, [&] { notify(at, InstallStep::opened, file); });
}

/// Writes a file of the install record: staged in a private directory beside
/// `path`, then renamed over it. Owner-only on POSIX: a saved original may hold
/// what its own file (~/.claude.json is often 0600) keeps from others.
core::Result<std::monostate> write_file(const fs::path& path, std::string_view bytes) {
    try {
        const core::PrivateDir staging(path.parent_path(), ".ulsp-install-");
        const fs::path staged = staging.path() / path.filename();
        {
            std::ofstream out(staged, std::ios::binary | std::ios::trunc);
#if !defined(_WIN32)
            std::error_code error;
            fs::permissions(staged, fs::perms::owner_read | fs::perms::owner_write, error);
            if (error) {
                return core::fail(io_error(staged, "cannot protect (" + error.message() + ")"));
            }
#endif
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            out.close();
            if (!out) {
                return core::fail(io_error(staged, "cannot write"));
            }
        }
        staging.replace(staged.filename(), path.filename());
    } catch (const core::IoError& e) {
        return core::fail(core::IoError("install", path.string() + ": " + e.problem(), e.fix()));
    }
    return std::monostate{};
}

std::vector<fs::path> missing_dirs(const fs::path& file) {
    std::vector<fs::path> missing;
    std::error_code error;
    for (fs::path dir = file.parent_path(); !dir.empty() && !fs::exists(dir, error);
         dir = dir.parent_path()) {
        missing.push_back(dir);
        if (dir == dir.parent_path()) {
            break;
        }
    }
    return missing; // deepest first
}

/// Makes the config's missing directories as its client would, and lists those
/// made here: not one that another process made since the plan.
std::error_code create_dirs(RecordEntry& entry) {
    std::error_code error;
    const auto missing = missing_dirs(entry.file);
    for (auto dir = missing.rbegin(); dir != missing.rend() && !error; ++dir) {
        if (fs::create_directory(*dir, error)) {
            entry.created_dirs.insert(entry.created_dirs.begin(), {*dir, directory_identity(*dir)});
        }
    }
    return error;
}

const FileEdit* edit_for(const ClientPlan& plan, const fs::path& file) {
    const auto it = std::ranges::find(plan.edits, file, &FileEdit::file);
    return it == plan.edits.end() ? nullptr : &*it;
}

/// Digest of the entry install wrote. v0.2 recorded none for a plain entry: it
/// is this plan's when planning again over the original gives the recorded bytes.
std::string recorded_digest(const RecordEntry& entry, const FileEdit& edit,
                            const std::optional<ConfigFile>& original) {
    if (!entry.entry_sha256.empty() || entry.existed != original.has_value()) {
        return entry.entry_sha256;
    }
    const auto planned = apply_edit(edit, original ? original->bytes : "");
    if (!planned || update::sha256_hex(planned.value()) != entry.installed_sha256) {
        return {};
    }
    const auto written = entry_text(edit, planned.value());
    if (!written) {
        return {};
    }
    const std::optional<std::string>& text = written.value();
    return text ? entry_digest(edit, *text) : std::string();
}

std::string unproven(const fs::path& file, const std::string& name) {
    return "left " + file.string() + " unchanged: nothing records that ulsp install wrote its " +
           name + "; if you do not want it, remove it by hand\n";
}

/// Publishes one planned file, journaled in `record` before and confirmed after.
core::Result<std::monostate> publish_entry(std::vector<RecordEntry>& entries, std::size_t i,
                                           const std::string& bytes,
                                           const std::optional<ConfigFile>& original,
                                           const fs::path& record, const fs::path& recoveries,
                                           std::string& report, const InstallObserver& at) {
    RecordEntry& entry = entries[i];
    ConfigPublication publication(entry.file, bytes, recoveries, entry.operation);
    notify(at, InstallStep::staged, entry.file);
    entry.identity = publication.identity();
    entry.staging = publication.staging();
    if (auto ok = write_file(record, record_json(entries)); !ok) {
        return ok;
    }
    notify(at, InstallStep::journaled, entry.file);
    core::Result<std::monostate> done = std::monostate{};
    if (original) {
        done = publication.capture(original->bytes);
        if (done) {
            notify(at, InstallStep::captured, entry.file);
        }
    }
    if (done) {
        done = publication.publish();
    }
    if (done) {
        notify(at, InstallStep::published, entry.file);
        entry.applied = true;
    } else {
        entry.identity.clear();
        entry.staging.clear();
    }
    if (auto ok = write_file(record, record_json(entries)); !ok) {
        publication.keep_staging(); // the journal still tells which it was
        return core::fail(io_error(entry.file, "could not record its edit: " +
                                                   (done ? "" : done.error().problem() + "; ") +
                                                   ok.error().problem()));
    }
    if (!done) {
        return done;
    }
    notify(at, InstallStep::confirmed, entry.file);
    done = publication.settle();
    if (done && original) {
        report += "kept the previous " + entry.file.string() + " at " +
                  publication.backup().string() + "\n";
    }
    return done;
}

/// What uninstall does with one config.
struct Removal {
    std::string note;                  // for the user, when the config is left alone
    std::optional<std::string> target; // the new contents
    bool remove = false;               // delete the file instead
    bool partial = false;              // only the entry goes: the rest changed
};

core::Result<Removal> plan_removal(const RecordEntry& entry, const FileEdit* edit,
                                   const ConfigFile& live, const fs::path& original_path) {
    const std::string file = entry.file.string();
    const bool published = entry.applied || same_file(entry.identity, live.identity) ||
                           was_published(entry.staging, entry.identity);
    const bool exact = update::sha256_hex(live.bytes) == entry.installed_sha256;
    Removal out;
    // A v0.2 record has no identity: its exact bytes are the evidence there is.
    if (published && exact && !entry.existed &&
        (entry.identity.empty() || same_file(entry.identity, live.identity))) {
        out.remove = true;
        return out;
    }
    auto original = entry.existed ? read_config(original_path)
                                  : core::Result<std::optional<ConfigFile>>(std::nullopt);
    if (!original) {
        return core::fail(original.error());
    }
    if (published && exact && entry.existed) {
        auto& saved = original.value();
        if (!saved) {
            return core::fail(io_error(original_path, "the saved original is missing"));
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

core::Result<std::string> install_client(const ClientPlan& plan, const fs::path& records,
                                         bool dry_run, const InstallObserver& at) try {
    const ClientInstallLock lease(
        records.parent_path() / (records.filename().string() + "-locks") / plan.client, dry_run);
    const fs::path dir = records / plan.client;
    std::error_code error;
    if (fs::exists(dir / "record.json", error)) {
        const auto outdated = is_outdated(plan, dir);
        if (!outdated) {
            return core::fail(outdated.error());
        }
        const std::string head =
            "ulsp is already installed for " + plan.client + " (record: " + dir.string() + ")";
        if (outdated.value()) {
            return head + ", with an entry this version would write differently; to update it: " +
                   "`ulsp uninstall --client " + plan.client + "`, then `ulsp install --client " +
                   plan.client + "`\n";
        }
        return head + "; `ulsp uninstall --client " + plan.client + "` first to reinstall\n";
    }
    const auto operation = config_operation_id();
    std::vector<RecordEntry> entries;
    std::vector<std::optional<ConfigFile>> originals;
    std::vector<std::string> results;
    std::string report;
    for (const FileEdit& edit : plan.edits) {
        core::Result<std::optional<ConfigFile>> read = open_config(edit.file, at);
        if (!read) {
            return core::fail(read.error());
        }
        std::optional<ConfigFile>& config = read.value();
        const std::string before = config ? config->bytes : "";
        core::Result<std::string> after = apply_edit(edit, before);
        if (!after) {
            return core::fail(core::ConfigError("install",
                                                edit.file.string() + ": " + after.error().problem(),
                                                after.error().fix()));
        }
        core::Result<bool> had_container = container_exists(edit, before);
        if (!had_container) {
            return core::fail(had_container.error());
        }
        report += unified_diff(edit.file.string(), before, after.value());
        const auto found = entry_text(edit, after.value());
        if (!found) {
            return core::fail(io_error(edit.file, found.error().problem()));
        }
        const std::optional<std::string>& written = found.value();
        if (!written) {
            return core::fail(io_error(edit.file, "cannot find the entry planned for it"));
        }
        RecordEntry entry;
        entry.file = edit.file;
        entry.existed = config.has_value();
        entry.installed_sha256 = update::sha256_hex(after.value());
        entry.created_container = !had_container.value();
        entry.entry_sha256 = entry_digest(edit, *written);
        entry.operation = operation;
        entries.push_back(std::move(entry));
        originals.push_back(std::move(config));
        results.push_back(std::move(after).value());
    }
    if (dry_run) {
        return report + "dry run: nothing written\n";
    }
    if (const auto failed = core::create_private_directories(dir)) {
        return core::fail(
            io_error(dir, "cannot create the install record directory (" + failed.message() + ")"));
    }
    const fs::path record = dir / "record.json";
    if (auto ok = write_file(record, record_json(entries)); !ok) {
        return core::fail(ok.error());
    }
    notify(at, InstallStep::recorded, record);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (const auto& original = originals[i]) {
            const fs::path saved = dir / (std::to_string(i) + ".orig");
            if (auto ok = write_file(saved, original->bytes); !ok) {
                return core::fail(ok.error());
            }
        }
    }
    notify(at, InstallStep::saved, dir);
    std::string done;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto retry =
            "run `ulsp uninstall --client " + plan.client + "` to undo the files already written";
        error = create_dirs(entries[i]);
        if (!entries[i].created_dirs.empty()) {
            if (auto ok = write_file(record, record_json(entries)); !ok) {
                return core::fail(core::IoError("install", ok.error().problem(), retry));
            }
        }
        if (error) {
            return core::fail(core::IoError("install",
                                            entries[i].file.string() +
                                                ": cannot create its directory (" +
                                                error.message() + ")",
                                            retry));
        }
        try {
            if (auto ok = publish_entry(entries, i, results[i], originals[i], record,
                                        records.parent_path() / "recoveries", done, at);
                !ok) {
                return core::fail(core::IoError("install", ok.error().problem(), retry));
            }
        } catch (const core::IoError& refused) { // the config's directory cannot be staged in
            return core::fail(core::IoError("install", refused.problem(),
                                            refused.fix() + ", then " + retry + " and retry"));
        }
        notify(at, InstallStep::settled, entries[i].file);
        done += "wrote " + entries[i].file.string() + "\n";
    }
    return done + "next: " + plan.next_steps + "\n";
} catch (const core::IoError& error) {

    return core::fail(error);
}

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
        const RecordEntry& entry = entries[i];
        const fs::path original = dir / (std::to_string(i) + ".orig");
        core::Result<std::optional<ConfigFile>> read = open_config(entry.file, at);
        if (read && !read.value() && !dry_run) {
            if (auto recovered =
                    recover_config(entry.file, entry.installed_sha256,
                                   entry.existed ? original : fs::path{}, entry.operation);
                !recovered) {
                return core::fail(recovered.error());
            }
            read = open_config(entry.file, at);
            if (read && read.value()) {
                done += "recovered " + entry.file.string() + " from an interrupted edit\n";
            }
        }
        if (!read) {
            return core::fail(read.error());
        }
        const std::optional<ConfigFile>& current = read.value();
        if (!current) {
            continue; // already gone
        }
        const ConfigFile& live = *current;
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
        if (removal.partial) {
            done += entry.file.string() + " changed since install: removed only the ulsp entry\n";
        }
        done += "kept the previous " + entry.file.string() + " at " +
                publication.backup().string() + "\nrestored " + entry.file.string() + "\n";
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
