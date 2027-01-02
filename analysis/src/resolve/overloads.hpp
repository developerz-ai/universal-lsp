// Which methods of a name a call can mean in Java, Kotlin, C# and Scala, by how many arguments
// it passes and where it stands. A class's own method that cannot be meant hides nothing: what
// the class is built on is asked next, as the compiler asks it. C and C++: cpp_overloads.cpp.
// Swift tells its methods apart by the labels of the arguments first: swift_labels.hpp.
//
// Only counts are compared, never types: of the arguments, and in C# and Kotlin of the types that a
// call writes. Where a count is not told, any method may be meant.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_OVERLOADS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_OVERLOADS_HPP

#include "lookup.hpp"
#include "tri.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// A call being resolved.
struct Call {
    /// How many arguments it passes; empty: not told.
    std::optional<std::uint8_t> passed;
    /// C#, Kotlin: how many types it writes, `Get<Row>(1)`; empty for none.
    std::optional<std::uint8_t> types;
    /// Swift: what it writes before its arguments (swift_labels.hpp); empty: not told.
    std::string_view labels;
    /// Where it is written: the file, and the definition around it.
    FileId file = 0;
    std::uint32_t from = extract::kNone;
    /// Set by a lookup: the class asked has methods of the name, none of which can be meant,
    /// and is built on a type that is not here. That one's is meant.
    bool of_library = false;
    /// Those methods. They stay guesses: one whose parameters were just changed has callers too.
    std::vector<SymRef> outgrown{};
    /// Set by a lookup: the methods that take it by a default which only what they override says.
    std::vector<SymRef> by_default{};
};

Call call_at(FileId file, const extract::FileFacts& facts, std::uint32_t ref);

/// How many arguments a method takes: `most` is kAnyArity for any number.
struct Counts {
    std::uint8_t least = 0;
    std::uint8_t most = extract::kAnyArity;
};

/// Of definition `def`; nothing where the syntax does not say, and in the other languages.
std::optional<Counts> counts_of(const FileRecord& there, std::uint32_t def);

/// Private by its word, or in a C# class by the want of one.
bool is_private(const FileRecord& there, std::uint32_t def);

/// Whether definition `def` is a component of a Java record, whose accessor a call of it runs:
/// `p.x()` of `record Point(int x)`.
bool makes_accessor(const FileRecord& there, std::uint32_t def);
/// `int x()`: written with nothing between its parentheses.
bool takes_no_arguments(const FileRecord& there, std::uint32_t def);

/// The languages where a class has several methods of a name, which the types of the arguments
/// tell apart, and where a method of a class leaves those it inherits beside it. In C++ it hides
/// them, but for a `using`. Swift tells them apart by the labels of the arguments first: one that
/// the call fits as well stands beside another.
bool overloads_by_type(std::string_view language);

/// The methods the call of `lookup`, which outlives this, may mean. Says yes to any when it is
/// resolving none.
class Overloads {
public:
    /// Whether the call that is resolved says what it passes. Untold: any method of the name may
    /// be meant, `kit` of `u.kit().read()`, whose own call is not the one resolved.
    enum class Passed : std::uint8_t { told, untold };

    explicit Overloads(Lookup& lookup, Passed passed = Passed::told)
        : in_(lookup), untold_(passed == Passed::untold) {}

    /// Maybe: a method that takes the call as it stands comes first.
    Tri takes(SymRef target) const;
    bool any_takes(const std::vector<SymRef>& targets) const;
    /// The call passes nothing and `target` has no parameter; a value that is read has none.
    bool takes_nothing(SymRef target) const;
    /// A definition was found, and no call like this one means it.
    bool refuses(const Outcome& o) const;

    /// Leaves of `found`, the methods of one class, those that take the call. When none does,
    /// leaves nothing and gives what the class has of the name.
    std::vector<SymRef> set_aside(std::vector<SymRef>& found) const;
    /// The same of what several places have of the name; all of them where none takes the call.
    void prefer_taking(std::vector<SymRef>& found) const;
    /// What a class means whose own methods are `own`, all set aside, when `inherited` take the
    /// call: its own, when it overrides one and says nothing of the default arguments.
    std::vector<SymRef> above(const std::vector<SymRef>& own, std::vector<SymRef> inherited) const;
    /// A base of the class that has `own` is not here: what of `own` may be meant all the same.
    std::vector<SymRef> past_library(std::vector<SymRef> own) const;
    /// Nothing above class `cls` takes the call: `own`, or nothing when a type that is not here
    /// has it.
    std::vector<SymRef> none_above(SymRef cls, std::string_view name,
                                   std::vector<SymRef> own) const;

    /// `nearest`, what a scope around the call has, refuses it: what the class that has it
    /// inherits, or a scope further out. None: neither has one that takes it.
    Outcome further(const Outcome& nearest, std::string_view name) const;

    /// What a class around the use has of `name` by a base, by another part of it or, in an
    /// extension, as the class that it is of: of the nearest that has it, from definition `from`
    /// of the file out to `to`, which is not asked. In `class In extends Base {}` of Java `hit()`
    /// is Base's, before one of the class or the file around In; in Dart it is not.
    Outcome inherited_around(std::string_view name, extract::RefContext context, std::uint32_t from,
                             std::uint32_t to) const;

    /// `o` without what the call cannot mean. In doubt when nothing of it takes the call.
    void settle(Outcome& o) const;
    /// `o` with what a rule passed over that has the name too, in the languages whose overloads
    /// are told apart by types, which nobody compares: what a class inherits beside its own
    /// method, `open(String)` beside `open(int)`, what other parts of it have, a Swift extension
    /// in another file, and the functions outside it that Kotlin goes on to. Reference `ref` may
    /// mean any of them, and an edge to one is no proof that it means no other.
    void or_passed_over(Outcome& o, std::uint32_t ref) const;
    /// `targets`, methods of one name, with those that their class has beside them, in its other
    /// parts and what it is built on.
    std::vector<SymRef> with_inherited(std::span<const SymRef> targets) const;

    /// The class whose member `target` is; none for what stands in no class.
    std::optional<SymRef> class_of(SymRef target) const;

private:
    /// `target` is not private, or stands where the call may name it.
    bool in_sight(SymRef target) const;
    /// `o`, or where it is nothing the methods that the call has outgrown, as guesses.
    void or_outgrown(Outcome& o) const;
    /// Kotlin's `constructor`: no class has those of its base beside its own.
    bool constructs(std::string_view language, Sid name) const;

    /// A class, and the definition the reference to a member of it stands in.
    struct Asked {
        SymRef cls;
        std::uint32_t enclosing = extract::kNone;
    };

    /// Whether class `of.cls` has `member`, declared in it or a base of it, and the reference
    /// may name it.
    bool inherits(const Asked& of, SymRef member) const;
    // overloads_beside.cpp
    /// Whether `member` may be meant beside all of `found`: it takes the reference, and none of
    /// them overrides or hides it. `beside`: what its class has of the name, itself too.
    bool stands_beside(SymRef member, const std::vector<SymRef>& found,
                       const std::vector<SymRef>& beside = {}) const;
    /// Whether `own` is `member` over again, as far as that is told.
    bool overrides(SymRef own, SymRef member, const std::vector<SymRef>& beside) const;
    /// Java: whether the parameters that both spell alike may be of the same types: not where a
    /// name that is not here is of `java.util.*` in one file and of `java.sql.*` in the other.
    bool java_spells_one(SymRef own, SymRef member) const;
    /// What call `ref` can name where its place tells: true, what a class has without an instance,
    /// `Big.of(1)` and `of(1)` in a static method; false, what an instance has.
    std::optional<bool> of_class(std::uint32_t ref) const;
    void add_inherited(const Asked& of, std::string_view name, extract::RefContext context,
                       std::vector<SymRef>& found) const;
    void add_other_parts(SymRef target, SymRef cls, std::vector<SymRef>& found) const;

    Lookup& in_;
    bool untold_ = false;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_OVERLOADS_HPP
