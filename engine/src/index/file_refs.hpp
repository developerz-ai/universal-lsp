// The references of files by where they stand and what they write, for who asks of many symbols or
// of many users of one: to go through a file for each of its definitions takes time with the square
// of its length. Who asks once pays for one pass, and no more.
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_REFS_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_REFS_HPP

#include "analysis/support/strings.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/aliases.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Of one thread.
class FileRefs {
public:
    /// The references it knows before it forgets them, in the order of 100 MiB: who renames what
    /// thousands of files use asks of them all, of each a few times and then no more.
    static constexpr std::size_t most_kept = std::size_t{1} << 22;

    /// `snap` must outlive it.
    explicit FileRefs(const IndexSnapshot& snap, std::size_t most = most_kept)
        : snap_(snap), most_(most), aliases_(snap), constructors_(snap) {}

    /// The references of `file`, no config, that write `name`, in the order of the text: those in
    /// the definitions `scopes`, ascending (kNone: in none), and the imports of the whole file.
    /// Ruby's `till.total = 1` writes `total=`. No label of an argument, which names a parameter.
    /// The first time a file is gone through; from the second on it is known by all its names.
    std::vector<std::uint32_t> of_name(std::uint32_t file, std::span<const std::uint32_t> scopes,
                                       std::string_view name);

    /// Of `file`, no less than the references in definition `scope` that may be `target` by
    /// whatever name: its own, that of an import or of an accessor, an attribute's short one, or
    /// none, as `super(1)`.
    std::vector<std::uint32_t> of_symbol(std::uint32_t file, std::uint32_t scope,
                                         analysis::index::Row target);

    Aliases& aliases() noexcept { return aliases_; }

    Constructors& constructors() noexcept { return constructors_; }

    /// The references it knows now, by name and by symbol each: no more than `most` and those of
    /// the file asked about last.
    std::size_t kept() const noexcept { return kept_; }

private:
    using Rows = std::vector<std::uint32_t>;

    struct Place {
        std::uint32_t scope = 0;
        std::uint32_t ref = 0;
    };

    using Places = std::vector<Place>; // by scope, then by the order of the text
    using ByName = analysis::FlatMap<std::string_view, Places>;

    struct Named {
        ByName in; // but for imports
        analysis::FlatMap<std::string_view, Rows> imports;
    };

    using Aliased = analysis::FlatMap<std::string_view, Rows>;

    struct Otherwise {
        Places running; // `super(1)`
        Places all;
        /// Of the definitions asked about, by the names that a reference may have where it is
        /// declared. What the whole file's have reads the imports of many another file.
        analysis::FlatMap<std::uint32_t, Aliased> aliased;
    };

    const Named& named(std::uint32_t file);
    Otherwise& otherwise(std::uint32_t file);
    const Aliased& aliased(std::uint32_t file, std::uint32_t scope);
    /// Before an answer is made, and never while it is: what it goes by has to stay.
    void forget_if_full();

    const IndexSnapshot& snap_;
    std::size_t most_;
    Aliases aliases_;
    Constructors constructors_;
    std::set<std::uint32_t> once_; // asked about by a name before, and not known by all of them
    analysis::FlatMap<std::uint32_t, Named> named_;
    analysis::FlatMap<std::uint32_t, Otherwise> otherwise_;
    std::size_t kept_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_REFS_HPP
