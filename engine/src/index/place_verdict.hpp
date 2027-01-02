// What a place that spells a name can come to for a symbol (index/name_verdict.hpp says which), and
// what the rules for it share.
#ifndef ULSP_ENGINE_SRC_INDEX_PLACE_VERDICT_HPP
#define ULSP_ENGINE_SRC_INDEX_PLACE_VERDICT_HPP

#include "analysis/graph/vocabulary.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::indexer {

enum class NameVerdict : std::uint8_t {
    known,     // a reference the index lists, or the symbol's own definition
    explained, // means something else
    presumed,  // so too as far as what stands before it says, and nothing proves it
    quoted,    // a string that spells it
    along,     // the symbol by another definition: a constructor, or one more of its own
    again,     // a definition that may be the symbol's too, or a use of that one
    taken,     // an import statement that takes it, proven, and no edge says so
    open,
};

/// What is said of the code of another language at a place.
struct GuestVerdict {
    std::uint32_t begin;
    std::uint32_t end;
    std::string language;
    NameVerdict verdict;
};

/// What the certain and the guessed edges of a scope say of a name that its code writes, to who
/// asks about the subject.
struct ScopeReach {
    bool subject = false;
    bool listed = false;    // reference_sites() lists the place, by an edge of its scope
    bool along = false;     // the subject by another definition (NameVerdict::along)
    bool again = false;     // a definition that may be the subject's
    bool guessed = false;   // edges to others that are not certain
    bool unsure = false;    // any edge that is not certain
    std::size_t others = 0; // by certain edges
    std::size_t proven = 0; // the same, with the subject
    std::size_t ways = 0;   // written_way() of its references
    bool single = false;    // of one reference: what the index keeps of it by itself
};

/// What the function is called that a script's `module.exports = function make() {}` hands
/// out, its name or none: `make` is a definition in it.
inline constexpr std::string_view module_function = "exports";

/// Whether `text` declares `name` as a type parameter: `<T: Shop>`, `where T: Shop`,
/// `<T extends Shop>`, `template <class T>`, `T = TypeVar(...)`, Go's `[T Shop]`. What
/// a type parameter has as members its text does not say.
bool type_parameter(std::string_view text, std::string_view name);

/// What a file has at its top level under the subject's name.
enum class Has : std::uint8_t {
    untold,
    either, // the subject or another of the name, and nothing says which
    subject,
    another, // a definition of the name that is not the subject's
};

/// What the written type of a value says of a member that it is asked for.
enum class ByType : std::uint8_t {
    open,     // it may be the subject's
    presumed, // another's, though no type of this workspace that the value has gives one
    another,
};

/// What an import whose text is `spec` binds to `bound`, where the path says it: `open` of
/// Kotlin's `till.open` and of Rust's `till::{open as start, shut}`.
std::string_view taken_from(std::string_view spec, std::string_view bound);

/// The receivers that mean the object or type the code is in, or what that is built on: `self`,
/// `this`, `super`. C#'s `base` and PHP's `parent` are variables like any other elsewhere.
bool self_word(std::string_view word, std::string_view language);

/// Those of them that mean what the type is built on, and never that type: `super`, `parent`.
bool base_word(std::string_view word, std::string_view language);

/// The receivers a script reads its own globals and exports through.
bool module_word(std::string_view word);

/// Whether a module is a value like any other there, which a call may be handed. A
/// script's is too, but `x.run` there reads a plain object unless `x` is a loaded module.
bool module_is_value(std::string_view language);

/// Whether what stands in no type is read of a value there: a file of GDScript is a class, and a
/// package of Perl. A function of Scala that is in none is an extension.
bool had_by_values(std::string_view language, analysis::graph::NodeKind kind);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_PLACE_VERDICT_HPP
