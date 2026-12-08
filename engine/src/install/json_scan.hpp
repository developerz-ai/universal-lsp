// The JSONC scanner behind json_edit.hpp: where each object and member sits
// in the text (byte offsets), never what it means, so an edit can splice the
// user's bytes and leave everything else alone. Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_JSON_SCAN_HPP
#define ULSP_ENGINE_SRC_INSTALL_JSON_SCAN_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::install::detail {

struct Member {
    std::string key;
    std::size_t key_begin = 0;
    std::size_t value_begin = 0;
    std::size_t value_end = 0;
};

struct Object {
    std::size_t open = 0;
    std::size_t close = 0;
    std::vector<Member> members;
};

/// The root object, then each object along `path`; stops at the first missing key.
struct Walk {
    std::vector<Object> objects; // objects[0] is the root
    std::size_t matched = 0;     // how many path keys exist
};

core::Result<Walk> walk(std::string_view text, std::span<const std::string> path);

} // namespace ulsp::install::detail

#endif // ULSP_ENGINE_SRC_INSTALL_JSON_SCAN_HPP
