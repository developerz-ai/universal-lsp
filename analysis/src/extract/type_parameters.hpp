// Where a name is a declared type parameter: `T` inside `<T extends Shape> void
// f(T x)` (Java), `func Two[K, T any](x T)` and `func (b *Box[T]) Use(x T)`
// (Go), `function f<T>(x: T)` (TypeScript). A type reference spelled like one
// names no class, and a lexical binding must not read it as one.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_TYPE_PARAMETERS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_TYPE_PARAMETERS_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Built on first use, one walk per tree: a reference costs a lookup, never a
/// climb to the root (which is quadratic in a wide or deep file).
class TypeParameters {
public:
    explicit TypeParameters(std::string_view source) : source_(source) {}

    /// `type` (a reference's name node, spelling `name`) is inside a
    /// declaration that lists `name` as a type parameter.
    [[nodiscard]] bool declares(TSNode type, std::string_view name);

private:
    /// Byte ranges of the declarations that list a name, by that name: sorted,
    /// disjoint, so a reference costs a binary search however many there are.
    using Scopes =
        std::unordered_map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>;

    [[nodiscard]] Scopes collect(TSNode root) const;

    std::string_view source_;
    std::unordered_map<const TSTree*, Scopes> by_tree_; // an injected tree has its own
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_TYPE_PARAMETERS_HPP
