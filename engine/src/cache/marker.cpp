#include "engine/cache/marker.hpp"

#include "cache/marker_files.hpp"
#include "engine/core/error.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/rpc/json.hpp"

#include <random>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace ulsp::cache {

namespace fs = std::filesystem;

fs::path marker_path(const fs::path& root) {
    return root / ".ulsp" / "index.json";
}

std::string detail::marker_temp_name(const fs::path& path, const MarkerHooks& hooks) {
    if (hooks.next_temp_name) {
        return hooks.next_temp_name();
    }
    // Draw from the standard library's operating-system entropy source on
    // the supported platforms. An exclusive create still handles collisions.
    try {
        std::random_device random;
        return "marker." + std::to_string(random()) + "." + std::to_string(random()) + "." +
               std::to_string(random()) + "." + std::to_string(random()) + ".tmp";
    } catch (const std::runtime_error&) {
        marker_io_error("cannot generate a temporary name for", path,
                        std::make_error_code(std::errc::io_error));
    }
}

namespace {

/// What the marker would be written into, when it cannot be: "'/w' cannot be written to (...)".
std::string unwritable(const fs::path& root) {
    const fs::path own = marker_path(root).parent_path();
    std::error_code ec;
    const bool there = fs::is_directory(fs::symlink_status(own, ec));
    const fs::path& at = there ? own : root;
    const auto refused = core::writing_refused(at);
    return refused ? "'" + at.string() + "' cannot be written to (" + refused.message() + ")" : "";
}

constexpr const char* seam = "cache::write_marker";
constexpr const char* fix = "use a writable real .ulsp directory, or run with --no-marker";

} // namespace

void detail::marker_io_error(std::string_view action, const fs::path& path, std::error_code error) {
    std::string problem = std::string(action) + " '" + path.string() + "': " + error.message();
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted ||
        error == std::errc::read_only_file_system) {
        throw MarkerRefused(seam, std::move(problem), fix);
    }
    throw core::IoError(seam, std::move(problem), fix);
}

void write_marker(const fs::path& root, const Marker& marker) {
    if (auto refused = unwritable(root); !refused.empty()) {
        throw MarkerRefused(seam, std::move(refused), fix);
    }
    rpc::MutDoc doc;
    const auto obj = doc.object();
    doc.set(obj, "format", doc.integer(marker.format));
    doc.set(obj, "engine_version", doc.string(marker.engine_version));
    doc.set(obj, "cache_dir", doc.string(marker.cache_dir));
    doc.set(obj, "epoch", doc.integer(static_cast<std::int64_t>(marker.epoch)));
    doc.set(obj, "complete", doc.boolean(marker.complete));
    detail::write_marker_files(root, doc.write(obj) + "\n", {}, marker.cache_dir);
}

MarkerRead read_marker(const fs::path& root) {
    const fs::path path = marker_path(root);
    constexpr std::size_t max_marker = std::size_t{64} << 10U; // one line of five fields
    // The repository's to write, too: nothing that is no plain file is opened to read.
    const auto text = core::read_regular_file(path, max_marker, core::Part::head);
    if (!text) {
        const auto refused = unwritable(root);
        return {std::nullopt, "no index marker at " + path.string() +
                                  (refused.empty() ? " (run `ulsp init`)" : ": " + refused)};
    }
    try {
        const auto doc = rpc::JsonDoc::parse(*text);
        const auto json = doc.root();
        Marker m;
        m.format = static_cast<std::uint32_t>(json.require("format").as_int());
        m.engine_version = std::string(json.require("engine_version").as_string());
        m.cache_dir = std::string(json.require("cache_dir").as_string());
        m.epoch = static_cast<std::uint64_t>(json.require("epoch").as_int());
        m.complete = json.require("complete").as_bool();
        return {m, {}};
    } catch (const core::Error& e) {
        return {std::nullopt, "index marker " + path.string() + " is unreadable: " + e.what() +
                                  " (run `ulsp init` to repair)"};
    }
}

std::string other_writer(const Marker& marker, const fs::path& cache_dir) {
    return marker.cache_dir == cache_dir.string() ? std::string()
                                                  : ", written by ulsp " + marker.engine_version +
                                                        " for the cache " + marker.cache_dir;
}

} // namespace ulsp::cache
