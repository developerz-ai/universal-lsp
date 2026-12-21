// A definition's shape (issue #362): the hash of its text with its own name
// left out, so `changes_since` can tell a renamed definition from a removal and
// an unrelated addition. Stored per definition beside its body and signature
// hashes (`DefDigest::shape`), computed once at extraction.
//
// What is left out: the declared name, by its span (`Defs::name_range`), and
// every other whole-identifier occurrence of the definition's simple name
// (`Defs::name`) inside its own range that can be a self-reference — a
// recursive call, `self.m` / `this->m` / `Self::m` / `C.m` from its own class
// C / `::m` for a C++ free function, a constructor named after its class, a
// mention in a comment or string. Each becomes one marker byte,
// so the layout around it still counts. Everything else is hashed byte-exact:
// another identifier that merely contains the name (`foo_bar`, `xfoo`), a
// member of anything else that shares it (`client.fetch`, `client.self.fetch`,
// `Other::m`, `super.m`), whitespace, comments. Renaming `old` to `fetch` around
// `client.fetch(...)` is still a rename.
#ifndef ULSP_ENGINE_INDEX_DEF_SHAPE_HPP
#define ULSP_ENGINE_INDEX_DEF_SHAPE_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The fewest non-whitespace bytes a definition's body (its text after its
/// signature, own name left out) must have for its shape to pair a rename.
/// Below it a body is too common to say which definition became which:
/// `pass`, `{}`, `return 0`, a one-line getter.
inline constexpr std::size_t min_shape_bytes = 32;

/// Whose member a definition is, as its own code may name it.
struct Owner {
    /// The definitions around it and its header's qualifier: `C` of `C.m`.
    std::vector<std::string_view> types;
    /// `::m` names it: a free function at file scope.
    bool global = false;
};

/// `text` with every whole-identifier occurrence of `name` that can name the
/// definition itself replaced by one marker byte (0x01): bare, or reached
/// through a receiver chain (`.`, `?.`, `->`, `::`, Lua's tight `obj:m`)
/// made only of `self`, `this`, `Self`, `cls`, `static`, `$this` and
/// `owner.types`, maybe from the global qualifier (`::m` only when
/// `owner.global`, `::C::m` when C is an owner). Anything else in the chain
/// (`client.self.m`, `D::m`, `f().m`, `super.m`) keeps it. An identifier byte
/// is an ASCII letter, digit, `_`, `$`, or any byte of a multi-byte UTF-8
/// sequence. An empty name erases nothing.
std::string erase_own_name(std::string_view text, std::string_view name, const Owner& owner = {});

/// The shape of definition `def` of `facts`, whose file's bytes are `text`;
/// 0 when the definition has no name, its range lies outside `text`, its
/// declared name outside its range, or its body is under min_shape_bytes — 0
/// pairs nothing.
std::uint64_t def_shape(const analysis::extract::FileFacts& facts, std::uint32_t def,
                        std::string_view text);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_DEF_SHAPE_HPP
