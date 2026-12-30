// The references of files by where they stand and what they write, for who asks of many symbols or
// of many users of one: each file is gone through once. Who asks of one symbol goes through its
// files alone, and needs none of this.
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_REFS_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_REFS_HPP

#include "engine/index/callers.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/aliases.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

class FileRefs {
public:
    /// `snap` must outlive it.
    explicit FileRefs(const IndexSnapshot& snap)
        : snap_(snap), aliases_(snap), constructors_(snap) {}

    /// Of `file`, no less than the references that spell `name`: those in the definitions `scopes`
    /// (kNone: in none) and the imports of the whole file, in the order of the text.
    std::vector<std::uint32_t> of_name(std::uint32_t file, std::span<const std::uint32_t> scopes,
                                       std::string_view name);

    /// Of `file`, no less than the references in definition `scope` that may be `target` by
    /// whatever name: its own, that of an import or of an accessor, or none, as `super(1)`.
    std::vector<std::uint32_t> of_symbol(std::uint32_t file, std::uint32_t scope,
                                         analysis::index::Row target);

    Aliases& aliases() noexcept { return aliases_; }

    Constructors& constructors() noexcept { return constructors_; }

private:
    struct Place {
        std::uint32_t scope = 0;
        std::uint32_t ref = 0;
    };

    using Places = std::vector<Place>; // by scope, then by the order of the text
    using ByName = std::unordered_map<std::string_view, Places>;

    struct Named {
        ByName in; // but for imports
        std::unordered_map<std::string_view, std::vector<std::uint32_t>> imports;
    };

    struct Otherwise {
        ByName aliased; // by the names that the reference may have where it is declared
        Places running; // `super(1)`
        Places all;
    };

    const Named& named(std::uint32_t file);
    const Otherwise& otherwise(std::uint32_t file);

    const IndexSnapshot& snap_;
    Aliases aliases_;
    Constructors constructors_;
    std::unordered_map<std::uint32_t, Named> named_;
    std::unordered_map<std::uint32_t, Otherwise> otherwise_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_REFS_HPP
