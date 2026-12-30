// TypeScript and JavaScript: a function, a class or a type is seen in the block it is written in.
// Where that is the body of the definition around it there is no more to say; in a callback
// (`describe("a till", () => { function make() {} })`, `const all = [() => { ... }, () => { ...
// }]`) nothing else says it. What an object is given, `kit.open = () => 1`, no bare name means.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_SCRIPT_BLOCKS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_SCRIPT_BLOCKS_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <string>
#include <string_view>
#include <unordered_map>

namespace ulsp::analysis::extract::detail {

class ScriptBlocks {
public:
    /// Of a file in `language`, whose text is `source`; of one without scripts every answer is
    /// empty.
    ScriptBlocks(std::string_view language, std::string_view source);

    /// The block that alone sees `item`, a definition's node, in the definition of the node `owner`
    /// (null: in none). Empty: the whole of `owner`, or of the file, sees it.
    Span around(TSNode item, TSNode owner);

private:
    Span seen_in(TSNode block, TSNode owner);

    std::string_view source_;
    bool scripts_;
    bool hoisted_; // JavaScript: a function of a block may be the script's
    std::unordered_map<const void*, Span> known_; // seen_in() of each block, once
};

/// The object that the function `item` is given to (Defs::receiver): `kit` of `kit.open = () => 1`,
/// `window` of `(window as any).open = ...`, `exports` of `module.exports = { open() {} }` too, and
/// kUndecided of what no plain path spells; behind kVariableToo where a variable of the name has
/// the function as well. Empty for any other node.
std::string given_object(TSNode item, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_SCRIPT_BLOCKS_HPP
