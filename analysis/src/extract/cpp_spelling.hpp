// The types of a C++ declaration as text: what tells two functions of one name apart.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_SPELLING_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_SPELLING_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// What a declarator declares: the next one in, or null at the name.
TSNode inner_declarator(TSNode node);

/// The namespace aliases of a file, by name: `namespace fs = std::filesystem;`.
using SpaceAliases = std::map<std::string, std::string, std::less<>>;

/// The tokens of types, one after the other. The path in front of a name is written in full,
/// less the `std` that a file may leave out: `fs::path` is `std::filesystem::path`.
class Spelling {
public:
    /// `bare`: with no path at all: `Row` is `shop::Row`, and `bank::Row` too.
    Spelling(std::string_view source, const SpaceAliases& aliases, bool bare)
        : source_(source), aliases_(aliases), bare_(bare) {}

    const std::string& text() const noexcept { return out_; }

    void add(std::string_view token) { out_ += token; }

    /// Those of a parameter that make its type: no name, no default value, no comment, no
    /// attribute, and no `const` of the value itself, which changes no function. One of what it
    /// points to comes first: `char const*` is `const char*`.
    void type(TSNode node) { type(node, Part::other, 0); }

    /// What tells one template head from another: kinds and types of the parameters
    /// and the constraints; no names, no defaults, `class` for `typename`.
    void head(TSNode list, int depth = 0);

    /// What the function declared by `node` returns: the type and its qualifiers,
    /// and every declarator around the function's own. Templates overload on it.
    void result(TSNode node);

private:
    /// Where in a type a node is: in the declarator of a parameter, which holds its name, or in
    /// another (`vector<int* const>`).
    enum class Part : std::uint8_t { other, declarator, parameter };

    void type(TSNode node, Part part, int depth);
    void path(TSNode node, Part part, int depth);
    /// What the first name of a path stands for, with a `::` behind it.
    std::string in_full(std::string_view first) const;

    std::string_view source_;
    const SpaceAliases& aliases_;
    bool bare_;
    std::string out_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_SPELLING_HPP
