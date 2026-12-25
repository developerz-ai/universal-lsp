#include "engine/install/installer.hpp"

#include "config_publication.hpp"
#include "config_recovery.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/install/diff.hpp"
#include "engine/update/verify.hpp"
#include "entry_update.hpp"
#include "file_edit.hpp"
#include "install_steps.hpp"

#include <algorithm>
#include <optional>
#include <system_error>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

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

/// `plan` with its `if_recorded` edit when the record in `dir` holds that file. Read
/// under the install lock: an install that records the hook meanwhile is seen.
core::Result<ClientPlan> as_recorded(const ClientPlan& plan, const fs::path& dir) {
    ClientPlan out{plan.client, plan.edits, plan.next_steps, {}};
    if (!plan.if_recorded) {
        return out;
    }
    const auto recorded = load_record(dir);
    if (!recorded) {
        return core::fail(recorded.error());
    }
    if (std::ranges::find(recorded.value(), plan.if_recorded->file, &RecordEntry::file) !=
        recorded.value().end()) {
        out.edits.push_back(*plan.if_recorded);
    }
    return out;
}

} // namespace

core::Result<std::string> install_client(const ClientPlan& requested, const fs::path& records,
                                         bool dry_run, const InstallObserver& at) try {
    const ClientInstallLock lease(records.parent_path() / (records.filename().string() + "-locks") /
                                      requested.client,
                                  dry_run);
    const fs::path dir = records / requested.client;
    core::Result<ClientPlan> resolved = as_recorded(requested, dir);
    if (!resolved) {
        return core::fail(resolved.error());
    }
    const ClientPlan& plan = resolved.value();
    std::error_code error;
    if (fs::exists(dir / "record.json", error)) {
        return update_entries(plan, dir, records.parent_path() / "recoveries", dry_run, at);
    }
    const auto operation = config_operation_id();
    std::vector<RecordEntry> entries;
    std::vector<std::optional<ConfigFile>> originals;
    std::vector<std::string> results;
    std::string recovered;
    std::string report;
    for (const FileEdit& edit : plan.edits) {
        core::Result<std::optional<ConfigFile>> read = open_config(edit.file, at);
        if (read && !read.value() && !dry_run) {
            // An install whose record is gone may have been killed with the config taken.
            auto put_back = recover_leftovers(edit.file, records.parent_path() / "recoveries");
            if (!put_back) {
                return core::fail(put_back.error());
            }
            recovered += put_back.value();
            read = open_config(edit.file, at);
        }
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
            const fs::path saved = original_path(dir, i);
            if (auto ok = write_file(saved, original->bytes); !ok) {
                return core::fail(ok.error());
            }
        }
    }
    notify(at, InstallStep::saved, dir);
    std::string done = std::move(recovered);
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

core::Result<ClientPlan> plan_install(std::string_view client, const Environment& env,
                                      const LaunchCommand& launch, bool hooks) {
    core::Result<ClientPlan> plan = plan_client(client, env, launch, hooks);
    if (plan && !hooks && client == "claude") {
        // The hook is planned last; whether it is written is the record's to say.
        plan.value().if_recorded =
            std::move(plan_client(client, env, launch, true).value().edits.back());
    }
    return plan;
}

std::vector<std::string> installed_clients(const fs::path& records) {
    std::vector<std::string> out;
    for (const std::string_view client : client_names()) {
        std::error_code error;
        if (fs::exists(records / client / "record.json", error)) {
            out.emplace_back(client);
        }
    }
    return out;
}

std::vector<std::string> outdated_clients(const Environment& env, const LaunchCommand& launch,
                                          const fs::path& records) {
    std::vector<std::string> out;
    for (std::string& client : installed_clients(records)) {
        const auto plan = plan_install(client, env, launch, false);
        const auto resolved =
            plan ? as_recorded(plan.value(), records / client) : core::Result<ClientPlan>(plan);
        const auto outdated = resolved ? has_outdated_entry(resolved.value(), records / client)
                                       : core::Result<bool>(false);
        if (outdated && outdated.value()) {
            out.push_back(std::move(client));
        }
    }
    return out;
}

core::Result<std::string> settle_installs(const fs::path& records, const InstallObserver& at) try {
    std::string report;
    for (const std::string& client : installed_clients(records)) {
        const ClientInstallLock lease(
            records.parent_path() / (records.filename().string() + "-locks") / client, false);
        core::Result<std::string> settled =
            settle_entries(client, records / client, records.parent_path() / "recoveries", at);
        if (!settled) {
            return core::fail(settled.error());
        }
        report += settled.value();
    }
    return report;
} catch (const core::IoError& e) { // another install holds the lock

    return core::fail(e);
}

} // namespace ulsp::install
