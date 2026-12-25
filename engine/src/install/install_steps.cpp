#include "install_steps.hpp"

#include "config_publication.hpp"
#include "config_recovery.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/update/verify.hpp"
#include "file_edit.hpp"

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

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

fs::path original_path(const fs::path& dir, std::size_t index) {
    return dir / (std::to_string(index) + ".orig");
}

core::Result<std::optional<ConfigFile>> open_or_recover(const RecordEntry& entry, std::size_t index,
                                                        const fs::path& dir, std::string& report,
                                                        const InstallObserver& at) {
    auto read = open_config(entry.file, at);
    if (!read || read.value()) {
        return read;
    }
    if (auto recovered =
            recover_config(entry.file, entry.installed_sha256,
                           entry.existed ? original_path(dir, index) : fs::path{}, entry.operation);
        !recovered) {
        return core::fail(recovered.error());
    }
    read = open_config(entry.file, at);
    if (read && read.value()) {
        report += "recovered " + entry.file.string() + " from an interrupted edit\n";
    }
    return read;
}

const FileEdit* edit_for(const ClientPlan& plan, const fs::path& file) {
    const auto it = std::ranges::find(plan.edits, file, &FileEdit::file);
    return it == plan.edits.end() ? nullptr : &*it;
}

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

bool is_published(const RecordEntry& entry, const ConfigFile& live) {
    return entry.applied || same_file(entry.identity, live.identity) ||
           was_published(entry.staging, entry.identity);
}

RecordEntry held_by(const RecordEntry& entry, const ConfigFile& live) {
    if (entry.previous && !is_published(entry, live)) {
        return before_update(entry);
    }
    RecordEntry held = entry;
    held.previous.reset();
    return held;
}

bool is_as_installed(const RecordEntry& entry, const ConfigFile& live) {
    return update::sha256_hex(live.bytes) == entry.installed_sha256 &&
           (entry.existed || entry.identity.empty() || same_file(entry.identity, live.identity));
}

std::string unproven(const fs::path& file, const std::string& name) {
    return "left " + file.string() + " unchanged: nothing records that ulsp install wrote its " +
           name + "; if you do not want it, remove it by hand\n";
}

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
        done = publication.capture(original->bytes,
                                   entry.previous ? original->identity : std::string());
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
        entry.previous.reset();
    } else if (entry.previous) {
        entry = before_update(std::move(entry));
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

} // namespace ulsp::install
