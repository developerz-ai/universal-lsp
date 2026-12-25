#include "index/affected_outside.hpp"

#include "engine/workspace/gitignore.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <string>

namespace ulsp::indexer {

std::vector<bool> outside_tests(const IndexSnapshot& snap, const TestFiles& tests,
                                const AffectedAsk& ask) {
    std::vector<bool> out(snap.files().size(), false);
    for (const std::string& path : tests.all()) {
        if (std::ranges::any_of(ask.outside, [&](const workspace::PathPattern& pattern) {
                return pattern.matches(path, false);
            })) {
            if (const auto file = snap.file_index(path)) {
                out[*file] = true;
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
