// `ulsp doctor`: one row per thing that can drift — engine version, cache
// directory (owner, mode, size), the index and its marker, watch limits,
// grammar ABI, and each language's extractor pin against the checkpoint.
// Exit 1 when any row fails.
#include "cli/verbs.hpp"
#include "engine/cache/marker.hpp"
#include "engine/version.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <span>
#include <system_error>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

struct Row {
    std::string check;
    bool ok = true;
    std::string detail;
};

std::uint64_t dir_bytes(const fs::path& dir) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            total += it->file_size(ec);
        }
    }
    return total;
}

std::string hex(std::uint64_t v) {
    std::array<char, 17> out{};
    std::snprintf(out.data(), out.size(), "%016llx", static_cast<unsigned long long>(v));
    return out.data();
}

Row cache_row(const Session& s) {
    try {
        cache::ensure_private_dir(s.cache_dir());
        return {"cache dir", true,
                s.cache_dir().string() + " (" + std::to_string(dir_bytes(s.cache_dir())) +
                    " bytes; all caches " +
                    std::to_string(dir_bytes(cache::cache_base(s.env().cache))) + " bytes)"};
    } catch (const core::Error& e) {
        return {"cache dir", false, e.what()};
    }
}

Row watch_row() {
#if defined(__linux__)
    std::ifstream in("/proc/sys/fs/inotify/max_user_watches");
    std::uint64_t limit = 0;
    if (!(in >> limit)) {
        return {"watch limit", false, "cannot read /proc/sys/fs/inotify/max_user_watches"};
    }
    constexpr std::uint64_t comfortable = 65536;
    return {
        "watch limit", limit >= comfortable,
        "fs.inotify.max_user_watches = " + std::to_string(limit) +
            (limit >= comfortable ? "" : " (raise it: sysctl fs.inotify.max_user_watches=524288)")};
#else
    return {"watch limit", true, "no per-directory watch limit on this platform"};
#endif
}

} // namespace

Answer verb_doctor(Session& s) {
    std::vector<Row> rows;
    rows.push_back({"engine", true, "ulsp " + std::string(version_string())});
    rows.push_back(cache_row(s));
    rows.push_back(watch_row());

    std::map<std::string, std::uint64_t> pinned;
    std::error_code ec;
    if (fs::exists(s.cache_dir() / cache::index_file, ec)) {
        try {
            const auto loaded = cache::load_checkpoint(s.cache_dir(), {});
            for (const auto& [id, version] : loaded.state.languages) {
                pinned[id] = version;
            }
            rows.push_back({"index", true,
                            "epoch " + std::to_string(loaded.state.meta.epoch) + ", " +
                                std::to_string(loaded.state.records.size()) + " files, " +
                                std::to_string(loaded.bytes) + " bytes, engine " +
                                loaded.state.meta.engine_version});
        } catch (const core::Error& e) {
            rows.push_back({"index", false, e.what()});
        }
    } else {
        rows.push_back({"index", false, "none for " + s.root().string() + " (run `ulsp init`)"});
    }
    const auto marker = cache::read_marker(s.root());
    rows.push_back({"marker", cache::usable(marker),
                    marker.marker ? cache::marker_path(s.root()).string() +
                                        (marker.marker->complete ? " complete" : " incomplete")
                                  : marker.problem});

    std::shared_ptr<const analysis::parse::LanguageRegistry> languages;
    try {
        languages = s.languages();
    } catch (const core::Error& e) {
        rows.push_back({"plugins", false, e.what()}); // the problem `ulsp serve` would hit
    }
    for (const auto& language :
         languages ? languages->languages()
                   : std::span<const std::shared_ptr<const analysis::parse::Language>>{}) {
        const auto abi = ts_language_abi_version(language->ts_language());
        const bool abi_ok = abi >= TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION &&
                            abi <= TREE_SITTER_LANGUAGE_VERSION;
        const auto it = pinned.find(std::string(language->id()));
        const bool drifted = it != pinned.end() && it->second != language->extractor_version();
        rows.push_back(
            {"language " + std::string(language->id()), abi_ok,
             "grammar ABI " + std::to_string(abi) + ", extractor " +
                 hex(language->extractor_version()) +
                 (drifted ? " (changed since the index: next sync re-extracts it)" : "")});
    }

    Answer a;
    std::size_t failed = 0;
    auto& d = s.doc();
    const auto arr = d.array();
    for (const Row& row : rows) {
        failed += row.ok ? 0 : 1;
        a.text += std::string(row.ok ? "ok    " : "FAIL  ") + row.check + ": " + row.detail + "\n";
        const auto obj = d.object();
        d.set(obj, "check", d.string(row.check));
        d.set(obj, "ok", d.boolean(row.ok));
        d.set(obj, "detail", d.string(row.detail));
        d.push(arr, obj);
    }
    d.set(s.data(), "checks", arr);
    a.summary =
        std::to_string(rows.size() - failed) + " of " + std::to_string(rows.size()) + " checks ok";
    a.text += a.summary + "\n";
    a.exit = failed == 0 ? Exit::ok : Exit::verdict_false;
    return a;
}

} // namespace ulsp::cli
