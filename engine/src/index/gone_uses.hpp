// Who still writes the name of a definition that is gone (engine/index/gone.hpp). Nothing in the
// index is about it, so a place is judged by what the file around it says: what the name is bound
// to there, the package, the type that a member is read of. In doubt it is a use: the answer says
// that it may be one, and a test that is left out is a red build nobody saw coming.
//
// Not index/name_verdict.hpp, which asks what a place means of a symbol that the index has: all it
// goes by is edges to that one and to others of its name.
#ifndef ULSP_ENGINE_SRC_INDEX_GONE_USES_HPP
#define ULSP_ENGINE_SRC_INDEX_GONE_USES_HPP

#include "engine/index/gone.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// A definition that is gone, and what its file said of it.
struct GoneName {
    GoneDefinition told;
    /// What its file is called since, where the diff renames that as well; "" where it does not.
    std::string since;
    std::string name; // simple
    std::string language;
    std::string package;
    /// The simple name of the type that it was a member of, of the module otherwise; "" for none.
    std::string owner;
    bool member = false;    // of a type or a module, by a value of it
    bool anywhere = false;  // the diff does not show whether it was a member, nor of what
    bool file_only = false; // no other file could name it
    bool provider = false;  // a framework gave its result to who takes its name (pytest)
    /// The overloads of it that stand where it did, as canonical nodes: what is proven to mean one
    /// of them may have meant this one before. find_uses() fills it in.
    std::vector<std::uint32_t> beside{};

    bool was_in(std::string_view path) const {
        return path == told.path || (!since.empty() && path == since);
    }
};

/// Fills in GoneDefinition::uses of each: of one that only moved, those that name it by where it
/// was. `expired` is polled before each file; false: it ended the search, and there may be more.
bool find_uses(const IndexSnapshot& snap, const std::filesystem::path& root,
               std::span<GoneName> names, const std::function<bool()>& expired);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_GONE_USES_HPP
