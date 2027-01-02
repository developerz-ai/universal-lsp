// What the index has of a symbol in the text of one file that it read, for a buffer of that file
// whose references stand as they did there (compared.hpp).
#ifndef ULSP_ENGINE_SRC_LSP_TOLD_HPP
#define ULSP_ENGINE_SRC_LSP_TOLD_HPP

#include "engine/index/reference_sites.hpp"
#include "lsp/compared.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>

namespace ulsp::lsp::detail {

/// What the index says of one reference of a buffer that is as it was.
enum class Told : std::uint8_t {
    another, // it means another symbol than the one asked about
    guess,
    proven,
};

/// What the index has of a symbol in a file, for told().
class Sites {
public:
    explicit Sites(std::span<const indexer::ReferenceSite> sites) {
        for (const auto& site : sites) {
            proven_.emplace(site.begin, site.certain);
            if (site.shared) {
                shared_.insert(site.begin);
            }
        }
    }

    /// Of a reference that is as `were` were.
    Told told(const Compared::Alike& were) const {
        std::optional<Told> all;
        for (const auto begin : were) {
            const auto site = proven_.find(begin);
            const auto one = site == proven_.end() ? Told::another
                             : site->second        ? Told::proven
                                                   : Told::guess;
            if (all.value_or(one) != one) {
                return Told::guess;
            }
            all = one;
        }
        return all.value_or(Told::another);
    }

    /// Whether another place of its code is proven, and of one that is as `were` were only the text
    /// says what it means: `this.exists = file.exists()`.
    bool of_the_text(const Compared::Alike& were) const {
        return std::ranges::all_of(were, [&](auto begin) { return shared_.contains(begin); });
    }

    /// Whether the index has each for a guess, and no proof beside it in its code.
    bool guesses(const Compared::Alike& were) const {
        return std::ranges::all_of(were, [&](auto begin) {
            const auto site = proven_.find(begin);
            return site != proven_.end() && !site->second && !shared_.contains(begin);
        });
    }

private:
    std::map<std::uint32_t, bool> proven_; // by where it begins
    std::set<std::uint32_t> shared_;       // indexer::ReferenceSite::shared
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_TOLD_HPP
