// libFuzzer: arbitrary bytes -> the `.git/index` reader (engine/workspace/git_index.hpp),
// a binary file that comes from the repository being indexed. The first byte picks the
// object format and where the rest splits into an index and the shared one it may name.
// A finding is a crash, a sanitizer report, a hang, or a list out of git's order (the
// lookups are binary searches).
#include "engine/core/error.hpp"
#include "engine/workspace/git_index.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {

void require(bool holds) {
    if (!holds) {
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::string_view bytes(reinterpret_cast<const char*>(data) + 1, size - 1);
    const auto format = (data[0] & 1U) != 0 ? ulsp::workspace::ObjectFormat::sha256
                                            : ulsp::workspace::ObjectFormat::sha1;
    // A second "DIRC" starts the shared index, so a seed is two files end to end.
    const std::size_t next = bytes.find("DIRC", 4);
    const std::string_view index = bytes.substr(0, next);
    const std::string_view shared =
        next == std::string_view::npos ? std::string_view() : bytes.substr(next);
    try {
        const auto tracked = ulsp::workspace::parse_git_index(
            index, format, [&](const std::string&) { return shared; });
        for (std::size_t i = 0; i < tracked.size(); ++i) {
            const std::string_view path = tracked.path(i);
            require(i == 0 || tracked.path(i - 1) < path);
            require(tracked.contains(path));
            if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos) {
                const auto in = tracked.under(path.substr(0, slash));
                require(in.begin <= i && i < in.end);
            }
        }
    } catch (const ulsp::core::IntegrityError&) {
        return 0;
    }
    return 0;
}
