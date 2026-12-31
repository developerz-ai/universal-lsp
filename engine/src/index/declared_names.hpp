// What a file declares under one name, for who asks what the bare name would mean at a place of it
// (index/taken_names.hpp). Its definitions and its imports: of the variables the syntax tells.
#ifndef ULSP_ENGINE_SRC_INDEX_DECLARED_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_DECLARED_NAMES_HPP

#include "index/side_by_side.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// What a bare name means somewhere.
struct Meant {
    std::uint32_t at = 0; // where that is declared; of an import where the statement begins
    analysis::extract::Span within; // the code that sees it
    /// A thing of the same name would hide it, or be hidden; else both may stand side by side.
    bool one = true;
};

/// The names of the members that the types of a file declare, by where they begin: nobody reads one
/// from the scopes around.
std::vector<analysis::extract::Span> members_of(const analysis::extract::FileFacts& facts);

class DeclaredNames {
public:
    /// Those of `facts`, whose text has `size` bytes, that are called `name` and get in the way of
    /// `subject`, a definition of any file. `implicit_self`: a bare name may be a member.
    DeclaredNames(const analysis::extract::FileFacts& facts, std::uint32_t size,
                  std::string_view name, const DefinedIn& subject, bool implicit_self);

    /// The innermost that code at `at` sees.
    std::optional<Meant> seen_from(std::uint32_t at) const;

    /// What a definition or an import declares at `at`.
    std::optional<Meant> declared_at(std::uint32_t at) const;

    /// Whether the definition at `at` is told apart from the subject by what it is.
    bool apart_at(std::uint32_t at) const;

    /// Where a method of the name begins that is of the same object as the one that begins at `at`,
    /// `{ load() {}, fetch() {} }`. An object is no definition: in `text`, the file's, no bracket
    /// is left open between the two.
    std::optional<std::uint32_t> beside_in_object(std::uint32_t at, std::string_view text) const;

    /// Whether the statement around `at` hands the name on, `export { load } from './a'`.
    bool handed_on(std::uint32_t at) const;
    /// Where the first one that does begins.
    std::optional<std::uint32_t> handed_on() const;

    /// Whether the import statement around `at` gives what it calls `other` this name: `fetch` of
    /// `import { load as fetch }`.
    bool gives(std::string_view other, std::uint32_t at) const;

private:
    Meant of_def(std::uint32_t def, SideBySide side) const;
    Meant of_import(std::uint32_t import, std::uint32_t bound) const;
    bool is_member(std::uint32_t def) const;

    const analysis::extract::FileFacts& facts_;
    std::uint32_t size_;
    bool implicit_self_;
    bool overloaded_; // an import may bring a function that stands beside the subject
    std::vector<std::pair<std::uint32_t, SideBySide>> defs_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> bound_; // import, bound name
    std::vector<analysis::extract::Span> handed_on_;             // the statements
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_DECLARED_NAMES_HPP
