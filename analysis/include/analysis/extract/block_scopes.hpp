// Ruby: a method that is written in a block belongs to what the block runs on. A `def` or a
// `let(:till)` in `describe "a till" do` is of that example group and of those nested in it: no
// class has it, and no other file. One in `shared_examples` is of every group that includes them.
#ifndef ULSP_ANALYSIS_EXTRACT_BLOCK_SCOPES_HPP
#define ULSP_ANALYSIS_EXTRACT_BLOCK_SCOPES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

/// The blocks of a file that have methods of their own: its suites (`describe`, `context`) and
/// its titled parts (`shared_examples`, `task`). None for another language than Ruby.
class BlockScopes {
public:
    explicit BlockScopes(const FileFacts& facts);

    bool empty() const noexcept { return spans_.empty(); }

    /// The innermost around byte `at`; kNone: the file.
    std::uint32_t at(std::uint32_t at) const;

    /// Whether `inner` is `outer` or in it: every one is in the file.
    bool within(std::uint32_t inner, std::uint32_t outer) const;

    /// Whether what `scope` defines is seen in it alone: a suite's is, a titled part's may be
    /// used wherever that is included.
    bool confines(std::uint32_t scope) const { return scope != kNone && suites_[scope]; }

    /// Whether a titled part is around it, itself too: it may use what an includer defines.
    bool shared(std::uint32_t scope) const;
    /// How many are around it, itself too: 0 for the file.
    std::uint32_t depth(std::uint32_t scope) const;

private:
    std::vector<Span> spans_;            // in document order, an outer one first
    std::vector<std::uint32_t> parents_; // of each
    std::vector<bool> suites_;
};

/// The definitions of `facts` that no other file has a name for, sorted: those of a program that
/// a string of it quotes (FileFacts::quoted_at), the methods of an example group, the tests that
/// are known by their titles, what a block of TypeScript alone sees.
std::vector<std::uint32_t> confined(const FileFacts& facts);

/// A method of Ruby that is in no other definition, nor in a class without a name: its scope is
/// the block it is written in, or the file.
bool free_method(const FileFacts& facts, std::uint32_t def);

/// TypeScript: `def` is of a block (Defs::block), so no file can import it. Of JavaScript that is
/// not said: a function in `(function () { ... })()` may be what the file hands on. Nor of what is
/// in the value of a definition, `const useCart = defineStore("cart", () => { function add() {}
/// })`: that may hand on its `add`. Nor of a value with a name of its own, `export default
/// memo(function Row() {})`, which alone sees that.
bool of_a_block(const FileFacts& facts, std::uint32_t def);

/// The code that sees a definition in a function by its name: the block it is written in
/// (Defs::block), else all of that function. Empty for one that no function has.
Span seen_within(const FileFacts& facts, std::uint32_t def);
/// Whether the code at byte `at` is in that, or `def` has none.
bool seen_at(const FileFacts& facts, std::uint32_t def, std::uint32_t at);

/// TypeScript, JavaScript: the object that function `def` is given to (Defs::receiver), `kit` of
/// `kit.open = () => 1`, `exports` of what a CommonJS module hands on. Empty for any other.
std::string_view given_to(const FileFacts& facts, std::uint32_t def);

/// The same, where no variable of the name has it too: then no bare name means it, but in it the
/// one of `kit.open = function open() {}` (Defs::block). Empty for the function of `var open =
/// exports.open = function () {}`, which is that object's and the file's `open`.
std::string_view given_alone(const FileFacts& facts, std::uint32_t def);

/// In front of the object in Defs::receiver where a variable of the name has the function too.
inline constexpr char kVariableToo = '=';

/// The `exports` that given_to() says of `module.exports` too, and NamespaceAliases::name.
inline constexpr std::string_view kExports = "exports";

/// `Till` of a NamespaceAliases::target `new Till`: `export default new Till(1)` hands on what it
/// makes, which has no name. Empty for a target that is one.
std::string_view made_of(std::string_view target);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_BLOCK_SCOPES_HPP
