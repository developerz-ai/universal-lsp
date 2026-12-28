// A definition's shape (issue #362): the hash of its text with its own name
// left out, so `changes_since` can tell a renamed definition from a removal and
// an unrelated addition. Stored per definition beside its body and signature
// hashes (`DefDigest::shape`), computed once at extraction.
//
// What is left out: the declared name, by its span (`Defs::name_range`), and
// every other whole-identifier occurrence of the definition's simple name
// (`Defs::name`) inside its own range that is bare or behind one of its own
// receivers — a recursive call, `self.m` / `this->m` / `Self::m`, a
// constructor named after its class, a mention in a comment or string. Each
// becomes one marker byte, so the layout around it still counts. Everything
// else is hashed byte-exact: another identifier that merely contains the
// name (`foo_bar`, `xfoo`), any other member that shares it (`client.fetch`,
// `client.self.fetch`, `Other::m`, `super.m`), whitespace, comments.
//
// The rule is local and symmetric on purpose: a qualified self-call it keeps
// (`C.m` from C's own static m, C++ `::m`) makes that rename two changes, a
// missed pairing; reading which `C` or `::` it is would need scopes, and a
// guess wrong on one side only is what made pairings asymmetric.
#ifndef ULSP_ENGINE_INDEX_DEF_SHAPE_HPP
#define ULSP_ENGINE_INDEX_DEF_SHAPE_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::indexer {

/// The fewest non-whitespace bytes a definition's body (its text after its
/// signature, own name left out) must have for its shape to pair a rename.
/// Below it a body is too common to say which definition became which:
/// `pass`, `{}`, `return 0`, a one-line getter.
inline constexpr std::size_t min_shape_bytes = 32;

/// Used only when extraction skips the shape because of the per-file budget or
/// the name length limit. Unlike 0 (trivial or invalid shape), an unread shape
/// may hide a competing rename. The hash stream emits neither reserved value.
inline constexpr std::uint64_t unread_shape = UINT64_MAX;

/// `text` with every whole-identifier occurrence of `name` that can be the
/// definition itself replaced by one marker byte (0x01): a bare one, or one
/// behind a single access (`.`, `?.`, `->`, `::`, Lua's tight `obj:m`) on
/// `self`, `this`, `Self`, `cls`, `static` or `$this` that is not itself a
/// member. Every other is kept — `client.m`, `client.self.m`, `C.m`, `::m`,
/// `super.m`, `f().m` — on both sides of a rename alike: one the definition
/// did mean costs a missed pairing, never a wrong one. An identifier byte is
/// an ASCII letter, digit, `_`, `$`, or any byte of a multi-byte UTF-8
/// sequence. An empty name erases nothing.
std::string erase_own_name(std::string_view text, std::string_view name);

/// The shape of definition `def` of `facts`, whose file's bytes are `text`;
/// 0 when the definition has no name, its range lies outside `text`, its
/// declared name outside its range, or its body is under min_shape_bytes — 0
/// pairs nothing.
std::uint64_t def_shape(const analysis::extract::FileFacts& facts, std::uint32_t def,
                        std::string_view text);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_DEF_SHAPE_HPP
