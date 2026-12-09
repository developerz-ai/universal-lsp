#include "config_publication.hpp"

#include "engine/core/stdio.hpp"

#include <fstream>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

core::IoError failed(const fs::path& file, const std::string& problem) {
    return {"install", file.string() + ": " + problem, "check the file and retry"};
}

} // namespace

ConfigPublication::ConfigPublication(const fs::path& file, std::optional<std::string_view> bytes)
    : file_(file), staging_(file.parent_path(), ".ulsp-edit-"),
      backup_(staging_.path() / "previous") {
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

core::Result<std::monostate> ConfigPublication::capture(std::string_view expected) {
    // Keep the destination identifiable even if the process stops while its
    // name is vacant. Only the captured file is needed for recovery.
    {
        std::ofstream original_name(staging_.path() / "destination", std::ios::binary);
        original_name << file_.filename().string() << '\n';
        original_name.close();
        if (!original_name) {
            return core::fail(failed(file_, "could not record its recovery destination"));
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
    if (!fs::is_regular_file(fs::symlink_status(backup_, error)) || error) {
        return rollback(failed(file_, "changed while ulsp was editing it"));
    }
    std::ifstream in(backup_, std::ios::binary);
    const auto contents = core::read_stream(in);
    in.close();
    if (contents != expected) {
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
    }
    staging_.keep_contents(false);
    return std::monostate{};
}

core::Result<std::monostate> ConfigPublication::rollback(core::IoError failure) {
    if (captured_) {
        try {
            core::publish_new(backup_, file_);
            staging_.keep_contents(false);
        } catch (const core::IoError&) {
            return core::fail(core::IoError(
                "install",
                failure.problem() + "; the captured configuration is at " + backup_.string(),
                "reconcile the captured and current settings by hand"));
        }
    }
    return core::fail(std::move(failure));
}

} // namespace ulsp::install
