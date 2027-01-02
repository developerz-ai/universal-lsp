// What becomes of two definitions in one scope when a rename gives one of them the name of the
// other: the language tells them apart all the same, or one hides the other from then on.
#ifndef ULSP_ENGINE_SRC_INDEX_SIDE_BY_SIDE_HPP
#define ULSP_ENGINE_SRC_INDEX_SIDE_BY_SIDE_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <optional>

namespace ulsp::indexer {

/// A definition of a file.
struct DefinedIn {
    const analysis::extract::FileFacts* facts = nullptr;
    std::uint32_t def = 0;
};

enum class SideBySide : std::uint8_t {
    apart,   // by what they are: a type and a macro of Rust, a field and a method of Java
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

/// Whether a call of one of the two may run the other once both have one name: what hides the other
/// has its calls, and of two that may stand side by side both have those that pass as many
/// arguments as either takes, but where one takes a number and the other a text. Which of them fits
/// such a call better nobody asks. Nothing where that number does not say it: one is no function,
/// or an extension, which is given what it extends as well, or they are of Rust, where no call
/// chooses by it. Of C++ it is of two in one type: one below hides the other whatever it takes.
std::optional<bool> may_take_one_call(const DefinedIn& a, const DefinedIn& b);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SIDE_BY_SIDE_HPP
