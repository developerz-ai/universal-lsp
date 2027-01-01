// What becomes of two definitions in one scope when a rename gives one of them the name of the
// other: the language tells them apart all the same, or one hides the other from then on.
#ifndef ULSP_ENGINE_SRC_INDEX_SIDE_BY_SIDE_HPP
#define ULSP_ENGINE_SRC_INDEX_SIDE_BY_SIDE_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>

namespace ulsp::indexer {

/// A definition of a file.
struct DefinedIn {
    const analysis::extract::FileFacts* facts = nullptr;
    std::uint32_t def = 0;
};

enum class SideBySide : std::uint8_t {
    apart,   // by what they are: a type and a function of Rust, a field and a method of Java
    perhaps, // functions that may take other arguments, where a call tells by those
    hidden,  // one name, one of the two
};

/// Of two in one language.
SideBySide side_by_side(const DefinedIn& a, const DefinedIn& b);

/// The same of an extension of Kotlin or C#, `fun Till.load()`, `Load(this Till t)`, and a member
/// of the type that it is written for: that wins wherever it takes what is passed.
SideBySide beside_a_member(const DefinedIn& extension, const DefinedIn& member);

/// Whether function `of` can be given `passed` arguments; true where its file does not tell.
bool can_take(const DefinedIn& of, unsigned passed);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SIDE_BY_SIDE_HPP
