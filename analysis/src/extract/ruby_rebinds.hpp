// Ruby: a block runs on the `self` around it, unless what takes it hands it to `instance_eval`
// and its like, as `routes.draw do get "/" end` does. A bare call in it is then a call on that
// object, and not on the one whose method it is written in.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUBY_REBINDS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUBY_REBINDS_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <memory_resource>
#include <string>
#include <string_view>
#include <unordered_set>

namespace ulsp::analysis::extract::detail {

/// Where each method of the file at `root` starts that runs a block it is given on another
/// object (modifier::rebinds): `def draw(&block); eval_block(block); end`, by another method of
/// the file too.
std::pmr::unordered_set<std::uint32_t> ruby_rebinding(TSNode root, std::string_view source,
                                                      std::pmr::memory_resource* scratch);

/// What the blocks around `name`, a bare call, are given to, the innermost first: `each draw`.
/// Those with a receiver, for one of `self` keeps it. One of a class without a name
/// (`Class.new do`) is written `instance_eval`, for nothing else is told of it, and all that have
/// no receiver, `test "it" do` and a lambda, as one kOwnBlock.
std::string ruby_blocks_around(TSNode name, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUBY_REBINDS_HPP
