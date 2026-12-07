#include "engine/cache/marker.hpp"

#include "engine/cache/ulix.hpp"
#include "engine/core/error.hpp"
#include "engine/rpc/json.hpp"

#include <fstream>
#include <sstream>
#include <system_error>

namespace ulsp::cache {

namespace fs = std::filesystem;

fs::path marker_path(const fs::path& root) {
    return root / ".ulsp" / "index.json";
}

void write_marker(const fs::path& root, const Marker& marker) {
    const fs::path dir = root / ".ulsp";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        throw core::IoError("cache::write_marker",
                            "cannot create '" + dir.string() + "': " + ec.message(),
                            "make the workspace root writable, or run with --no-marker");
    }
    write_atomic(dir / ".gitignore", "*\n");
    rpc::MutDoc doc;
    const auto obj = doc.object();
    doc.set(obj, "format", doc.integer(marker.format));
    doc.set(obj, "engine_version", doc.string(marker.engine_version));
    doc.set(obj, "cache_dir", doc.string(marker.cache_dir));
    doc.set(obj, "epoch", doc.integer(static_cast<std::int64_t>(marker.epoch)));
    doc.set(obj, "complete", doc.boolean(marker.complete));
    write_atomic(marker_path(root), doc.write(obj) + "\n");
}

MarkerRead read_marker(const fs::path& root) {
    const fs::path path = marker_path(root);
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {std::nullopt, "no index marker at " + path.string() + " (run `ulsp init`)"};
    }
    std::ostringstream text;
    text << in.rdbuf();
    try {
        const auto doc = rpc::JsonDoc::parse(text.str());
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

} // namespace ulsp::cache
