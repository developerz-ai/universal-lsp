// What a diff takes away: a definition that it renames, deletes, or leaves behind with the file it
// moves. An index of the text after the diff has nothing of it, no name and no edge, and yet that
// is the change that breaks who uses it for sure. So the text before the diff is put together from
// the diff, and the name of what is gone from it looked for in the code of every file.
//
// A name proves nothing by itself: who writes it may mean another definition, and is left out where
// the index proves that, or where the imports, the package or the type before the name cannot be
// those of what is gone (index/gone_uses.hpp).
#ifndef ULSP_ENGINE_INDEX_GONE_HPP
#define ULSP_ENGINE_INDEX_GONE_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// A place that still writes the name.
struct GoneUse {
    std::uint32_t user = 0; // dense: the definition around it, or its file
    std::uint32_t file = 0; // index into IndexSnapshot::files()
    std::uint32_t line = 0; // 0-based

    friend bool operator==(const GoneUse&, const GoneUse&) = default;
};

struct GoneDefinition {
    std::string path; // of the file that had it
    std::string name; // qualified
    std::string kind;
    /// 1-based, in the text before the diff; 0 where the diff has too little of that to tell.
    std::uint32_t line = 0;
    std::vector<GoneUse> uses; // by path, then line, each line once for a user
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_GONE_HPP
