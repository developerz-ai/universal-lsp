// libFuzzer: arbitrary bytes -> what `ulsp update` and `ulsp plugin install` read off
// the network: the HTTP response, the release list, the signature and checksum files,
// a gzip, a release's tar and a plugin's. The first byte says which; the rest is what
// was received. A finding is a crash, a sanitizer report, a hang, or a plugin tree
// that holds a path outside itself.
#include "engine/core/error.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/update/archive.hpp"
#include "engine/update/http_wire.hpp"
#include "engine/update/release.hpp"
#include "engine/update/verify.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

using namespace ulsp;

void require(bool holds) {
    if (!holds) {
        std::abort();
    }
}

void read_tree(std::string_view tar) {
    const auto tree = install::read_plugin_archive(tar);
    require(tree.files.size() <= install::max_tree_files);
    for (const auto& file : tree.files) {
        const std::filesystem::path path(file.path);
        require(!path.empty() && path.is_relative());
        for (const auto& part : path) {
            require(part != ".." && part != "." && !part.empty());
        }
    }
}

void read_received(std::uint8_t which, std::string_view bytes) {
    constexpr std::size_t max_size = std::size_t{1} << 20U;
    switch (which % 8) {
    case 0: {
        const auto head = update::parse_head(bytes.substr(0, update::head_end(bytes).value_or(0)));
        if (head) {
            if (const auto location = head.value().header("location")) {
                const auto base = update::parse_url("https://github.com/o/r");
                const auto next = update::resolve_location(base.value(), *location);
                require(!next || next.value().tls);
            }
        }
        break;
    }
    case 1:
        static_cast<void>(update::decode_chunked(bytes));
        break;
    case 2:
        static_cast<void>(update::parse_releases(bytes));
        break;
    case 3:
        static_cast<void>(update::parse_sums(bytes));
        break;
    case 4: {
        static_cast<void>(update::parse_minisign_key(bytes));
        // 256 bits of key nobody has: no input is signed by it.
        const update::MinisignKey key{};
        static_cast<void>(update::verify_minisign(key, bytes, "message"));
        break;
    }
    case 5: {
        const auto out = update::gunzip(bytes, max_size);
        require(!out || out.value().size() <= max_size);
        break;
    }
    case 6:
        static_cast<void>(update::tar_member(bytes, "ulsp-linux-x64/bin/ulsp"));
        break;
    default:
        read_tree(bytes);
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    try {
        read_received(data[0], {reinterpret_cast<const char*>(data) + 1, size - 1});
    } catch (const core::Error&) {
        return 0;
    }
    return 0;
}
