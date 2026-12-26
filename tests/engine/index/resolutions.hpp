// All that a RESOLVE section says, for a test to compare.
#ifndef ULSP_TESTS_ENGINE_INDEX_RESOLUTIONS_HPP
#define ULSP_TESTS_ENGINE_INDEX_RESOLUTIONS_HPP

#include "engine/cache/stored_resolutions.hpp"

#include <string_view>
#include <vector>

namespace ulsp::test {

inline std::vector<analysis::resolve::FileResolution>
resolutions_of(const cache::StoredResolutions& stored) {
    std::vector<analysis::resolve::FileResolution> out;
    for (analysis::resolve::FileId file = 0; file < stored.files(); ++file) {
        out.push_back(stored.resolution(file));
    }
    return out;
}

inline std::vector<analysis::resolve::FileResolution> decode_resolutions(std::string_view section) {
    return resolutions_of(cache::StoredResolutions(section, {}));
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_INDEX_RESOLUTIONS_HPP
