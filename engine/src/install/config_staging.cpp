#include "config_staging.hpp"

#include "engine/core/handles.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/private_dir.hpp"

#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::install::staging {
namespace fs = std::filesystem;

core::IoError failed(const fs::path& file, const std::string& problem) {
    return {"install", file.string() + ": " + problem, "check the file and retry"};
}

std::string name(std::string_view operation) {
    return std::string(directory_prefix) +
           (operation.empty() ? std::string() : std::string(operation) + "-");
}

std::string destination_text(const fs::path& file, std::string_view operation) {
    return file.filename().string() + '\n' + std::string(operation);
}

bool is_private(const fs::path& path) {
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

bool is_owned(const fs::path& path) {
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
    auto read = read_config(path);
    if (!read) {
        return std::nullopt;
    }
    auto& file = read.value();
    return file ? std::optional<std::string>(std::move(file->bytes)) : std::nullopt;
}

std::vector<fs::path> directories(const fs::path& dir, std::string_view start) {
    std::vector<fs::path> out;
    std::error_code error;
    const auto prefix = fs::path(start).native();
    for (fs::directory_iterator entry(dir, error), end; !error && entry != end;
         entry.increment(error)) {
        if (entry->path().filename().native().starts_with(prefix) && is_private(entry->path())) {
            out.push_back(entry->path());
        }
    }
    return out;
}

std::string Stage::text() const {
    return dir.filename().string() + '\n' + identity;
}

std::optional<Stage> read_stage(const fs::path& staging, std::string_view marker) {
    const auto text = read_regular(staging / marker);
    if (!text) {
        return std::nullopt;
    }
    const auto line = text->find('\n');
    if (line == std::string::npos) {
        return std::nullopt;
    }
    // The directory is cleared away with all that is in it, and a repository can bring a marker
    // of its own: `..` is a filename too.
    const std::string name = text->substr(0, line);
    if (!name.starts_with(stage_prefix) || fs::path(name) != fs::path(name).filename()) {
        return std::nullopt;
    }
    return Stage{staging.parent_path() / name, text->substr(line + 1)};
}

namespace {

/// "" when it cannot be read.
std::string identity_in(const fs::path& path) {
    const auto read = read_config(path);
    if (!read) {
        return {};
    }
    const std::optional<ConfigFile>& file = read.value();
    return file ? file->identity : std::string();
}

} // namespace

std::optional<fs::path> taken_out(const Stage& stage) {
    std::error_code error;
    if (!is_private(stage.dir)) {
        return std::nullopt;
    }
    for (fs::directory_iterator entry(stage.dir, error), end; !error && entry != end;
         entry.increment(error)) {
        if (identity_in(entry->path()) != stage.identity) {
            return entry->path();
        }
    }
    return std::nullopt;
}

bool still_staged(const Stage& stage) {
    std::error_code error;
    if (!is_private(stage.dir)) {
        return false;
    }
    for (fs::directory_iterator entry(stage.dir, error), end; !error && entry != end;
         entry.increment(error)) {
        if (identity_in(entry->path()) == stage.identity) {
            // Ended between the two calls of the hard-link fallback: it has another name.
            return fs::hard_link_count(entry->path(), error) == 1 && !error;
        }
    }
    return false;
}

std::optional<fs::path> relocate(const fs::path& captured, const fs::path& name,
                                 const fs::path& retention) {
    if (retention.empty() || core::create_private_directories(retention)) {
        return std::nullopt;
    }
    std::error_code error;
    try {
        core::PrivateDir saved(retention, "config-");
        auto retained = saved.path() / name;
        error = core::move_file(captured, retained);
        if (error) {
            return std::nullopt;
        }
        saved.keep_contents(true);
        return retained;
    } catch (const core::IoError&) {
        return std::nullopt;
    }
}

} // namespace ulsp::install::staging
