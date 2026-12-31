// What the names of modules mean in a file of Elixir. `alias Shop.Till` binds `Till` from there to
// the end of its block, and a module inside another is called by its last name there; no other
// statement gives a module a short name.
#ifndef ULSP_ENGINE_SRC_INDEX_ELIXIR_ALIASES_HPP
#define ULSP_ENGINE_SRC_INDEX_ELIXIR_ALIASES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Whether `whole` is `module` or begins with it: `Shop.Till.Low` with `Shop.Till`.
bool within_module(std::string_view whole, std::string_view module);

/// `Shop.Till` of `Elixir.Shop.Till`, which means that whatever `Shop` is bound to; else `path`.
std::string_view without_root(std::string_view path);

class ElixirAliases {
public:
    /// The module of code whose own is not known: what a macro quotes is of who uses it.
    static constexpr std::string_view unknown = "?";

    struct Bound {
        std::string_view name;
        /// Where code sees it: `end` is kNone for a statement at the top of the file.
        analysis::extract::Span seen;
        /// The module it is bound to, as `Shop.Till`; behind `unknown` what follows it.
        std::string whole;
        /// The definition it stands in, kNone for none.
        std::uint32_t around = analysis::extract::kNone;
        /// Where the `alias` begins; kNone for a module that stands in another.
        std::uint32_t statement = analysis::extract::kNone;
        /// The statement gives the name itself, by `as:`.
        bool given = false;
        /// Else some name in the statement is bound twice.
        bool sure = true;
    };

    /// `text` is what `facts` were read of. Both outlive this.
    ElixirAliases(const analysis::extract::FileFacts& facts, std::string_view text);

    /// What code at `at` may mean by the bare `name`: the last one bound first, each module once.
    /// More than one where the last may be bound in another part of the block, the `do` of an
    /// `else`.
    std::vector<const Bound*> of(std::string_view name, std::uint32_t at) const;

    /// The whole name of what is written `module` at `at`. `sure`, where given, is made false when
    /// that is not said one way.
    std::string whole(std::string_view module, std::uint32_t at, bool* sure = nullptr) const;

    /// The module that `at` stands in, `unknown` in none and in a macro.
    std::string_view module_at(std::uint32_t at) const;

    const std::vector<Bound>& all() const noexcept { return bound_; }

private:
    /// Whether code at `at`, which both may be seen from, means `later` alone.
    bool hides(const Bound& later, const Bound& earlier, std::uint32_t at) const;

    const analysis::extract::FileFacts& facts_;
    std::string_view text_;
    std::vector<Bound> bound_;                                       // by where it begins
    std::map<std::string_view, std::vector<std::uint32_t>> by_name_; // rows of bound_
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ELIXIR_ALIASES_HPP
