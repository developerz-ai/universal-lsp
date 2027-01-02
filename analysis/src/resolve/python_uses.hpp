// What a name means in Python where the class of it does not say: an attribute that an instance is
// given beside a base, a value written where a type stands, a class called.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP

#include "analysis/extract/python_names.hpp"
#include "analysis/resolve/types.hpp"
#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class Lookup;

/// Asked from the file of a Lookup, which outlives it.
class PythonUses {
public:
    explicit PythonUses(Lookup& lookup) : in_(lookup) {}

    /// Whether `member` is an attribute that `self.x = 1` makes in a class with a base
    /// (modifier::handed): of its instances, and never of the class.
    bool of_instances(SymRef member) const;

    /// Whether the body of a class says what one of `found`, its members or a base's, is: a value,
    /// a type, a property, a method. What a class below assigns is that one then. Where a method
    /// assigns it too and nothing says more, each class has its own, as in Ruby.
    bool declared(std::span<const SymRef> found) const;

    /// The variable that reference `ref` names where a type or a base is written: `a: IncEx` of
    /// `IncEx = Union[int, str]`, `class Till(Base)` of `Base = declarative_base()`.
    Outcome value(std::uint32_t ref);

    /// `o`, what reference `ref` names, and, in an annotation, what the name is in the other of the
    /// two places where a version of Python looks it up (extract::kReadThere): a guess where these
    /// are not the same. What is bound nowhere above it is an error there, and no other view. Of
    /// `m.Till` the places say what `m` is.
    Outcome annotated(Outcome o, std::uint32_t ref);

    /// `o`, the member `name` of what an import binds `receiver` to, and the ones of what else its
    /// scope gives it: `try: from lib import api`, `except ImportError: api = Api()`. A guess, but
    /// where the statements at the top of the module leave one of them.
    Outcome or_assigned(Outcome o, std::string_view receiver, std::string_view name,
                        extract::RefContext context, std::uint32_t enclosing);

    /// Whether the type that Tier 3 has of the object `receiver` says all that it may be: it knows
    /// the values that this file gives the name, and none that a star or a package gives it.
    bool typed_here(std::string_view receiver, extract::RefContext context,
                    std::uint32_t enclosing);
    /// Else `typed`, a member by that type, is one of those: `named` is found without it.
    static Outcome or_typed(Outcome typed, const Outcome& named);

    /// `o`, that nothing is known to be `name` of the class `type`: what that may have, where which
    /// class it is, or a base of it, is a guess (`except ImportError: Till = object`), if anything.
    Outcome or_inherited(Outcome o, std::string_view type, std::string_view name,
                         extract::RefContext context, std::uint32_t enclosing);
    /// The same of `super().name` in a method of `owner`.
    Outcome or_above(const Outcome& o, SymRef owner, std::string_view name,
                     extract::RefContext context);

    /// `o`, what `name` means here by what its file has of it, or, where more than one statement
    /// may bind it or the module it is taken from has more to say, what those give that can be the
    /// last at this place (python_bound.hpp).
    Outcome as_bound(Outcome o, std::string_view name, extract::RefContext context,
                     std::uint32_t enclosing);

    /// The same of `name`, a member of what the file calls `receiver`. `o`: found by an import or a
    /// class of that name alone. `lacks`: extract::kOthersLack.
    Outcome member(Outcome o, std::string_view receiver, std::string_view name,
                   extract::RefContext context, std::uint32_t enclosing, bool lacks = false);

    /// `o`, a member of the class called `receiver`, wherever that is: a guess unless that is what
    /// the file calls so. `receiver` may be the last name of a chain, and then says no more;
    /// `whole`: it is all that the member is read on.
    Outcome held(Outcome o, std::string_view receiver, extract::RefContext context,
                 std::uint32_t enclosing, bool whole = false);

    /// What `name` means as a type in `enclosing`, in code at Lookup::at_.
    Outcome type_called(std::string_view name, std::uint32_t enclosing);

    /// `o`, the class that a type is spelled as. An annotation means what the module has in the
    /// end, and `Till()` what it has there; which of them `name` was read from is not told, so at
    /// the top of a module both have to be the one.
    Outcome as_type(Outcome o, std::string_view name, std::uint32_t enclosing);

    /// What the member `name` of a value of type `in` is where an annotation may have said that
    /// type at a place where its name means another than in the end (extract::kReadBetween): one of
    /// what each of the two classes has. Nothing where they are one.
    std::optional<Outcome> of_either_type(const TypeIn& in, std::string_view name,
                                          extract::RefContext context);

    /// What a call of `callee` gives: of a variable or an attribute (`object`: of whom), a Store
    /// where it holds the class (`kind = Store`). Nothing where it holds anything else, whose
    /// `__call__` nobody asks for.
    std::optional<TypeIn> given_by(SymRef callee, const TypeIn* object = nullptr);

    /// Of whom `member` is read where `object` is of a class below the one that declares it:
    /// `self.client` in one of a thousand tests, another of which gives itself another client.
    /// None where it is of that class, or nobody knows of which.
    std::optional<ReadOf> read_of(SymRef member, const TypeIn& object);

    /// What `Till(limit=3)` runs of class `cls`: its `__init__`, or the nearest base's. None where
    /// a constructor may be made that takes a field `keyword`: `limit: int` in the body of a class
    /// that a decorator is given, of a base of such a one, or of one with a base that is not here.
    std::optional<SymRef> constructor(SymRef cls, std::string_view keyword);

    /// Whether an import gives the name what a library has, by a module here too (`compat.py`).
    bool of_library(Sid name, std::uint32_t enclosing);

    /// only_defined(), for a file that asks again when a file comes beside the package `module`.
    bool defines(FileId module, Sid name);

private:
    /// What the classes of this file have by `name`: one of them may make the value that stands in
    /// for a module or a library's object, `except ImportError: db = _Db()`.
    std::vector<SymRef> of_stand_in(std::string_view name, extract::RefContext context) const;
    /// Each member `name` that one of `classes`, or only what is `above` the first, may have by its
    /// bases, as far as those are told: a guess.
    Outcome of_guessed_bases(std::vector<SymRef> classes, bool above, std::string_view name,
                             extract::RefContext context);
    /// What `module` says of the name. If it is a package this asks again when its statements bind
    /// the name otherwise, or a file comes beside it that is called so.
    const PythonName& watched(FileId module, Sid name);
    /// What the file has found of a name of its own.
    PythonName::Found& found(PythonName& its) const;
    /// `self.x = 1` in a method of its class makes `member`.
    bool assigned(SymRef member) const;
    /// What the statements give that may be the last to bind `name` for code of `context` here.
    const Workspace::ExportWalk& statements(Sid name, extract::RefContext context,
                                            std::uint32_t enclosing);
    /// Of a crowded() name, about which it says nothing.
    static const Workspace::ExportWalk& untold();
    /// The same; null where told_by_name().
    const Workspace::ExportWalk* bound(Sid name, extract::RefContext context,
                                       std::uint32_t enclosing);
    /// The lookups by the name say all there is to it.
    bool told_by_name(Sid name, std::uint32_t enclosing);
    const Workspace::ExportWalk& bound_by(Sid name, std::span<const std::uint32_t> rows);
    /// Import `row` binds `name` at the top of the module, and not for a function alone.
    bool of_module(Sid name, std::uint32_t row) const;
    /// `o`, the definition `def` in a function or a class, for code that finds an import of the
    /// name in one of these: the nearer of the two, or either where both are in the same.
    Outcome or_imported(Outcome o, std::uint32_t def, Sid name, extract::RefContext context,
                        std::uint32_t enclosing);
    /// `o`, the definition `def` of a class for code in its body: where it stands under a
    /// condition, `if NEW: class Row: ..`, that or what the name means outside of the class.
    Outcome or_outside(Outcome o, std::uint32_t def, std::string_view name,
                       extract::RefContext context);
    /// `name` of a module for code that runs at `at` here: python_read().
    const Workspace::ExportWalk& attribute(FileId module, Sid name, std::uint32_t at);
    Outcome read(FileId module, std::string_view name, extract::RefContext context,
                 std::uint32_t at);

    /// What a path may be: `shop.tills`, a class `tills` or the file of that name.
    struct Reached {
        std::vector<SymRef> defs;
        std::vector<FileId> modules;
        bool sure = false;    // it is the one
        bool outside = false; // it is what a module that is not here has
    };

    /// From what the first name of `path` is on, each next one an attribute of the modules before.
    Reached reached(const Workspace::ExportWalk& first, bool lacks, std::string_view path,
                    std::uint32_t at);
    /// What the name in annotation `ref`, one that the class around it has a class for further
    /// down, means to both versions of annotated(): the one of the class, and what is around the
    /// class. Nothing for any other name.
    std::optional<Outcome> above_its_class(std::uint32_t ref, extract::Annotation read);
    /// The file that the one import in view binds `name` to.
    std::optional<FileId> module_called(Sid name, std::uint32_t enclosing);
    /// Import `row` gives the name what one lookup in the module finds.
    bool plainly_taken(Sid name, std::uint32_t row);
    /// The arm of an `if` or a `try` that code of `enclosing` stands in, by a place of it, where a
    /// statement in one binds the name; else kNone.
    std::uint32_t in_arm(Sid name, std::uint32_t enclosing) const;
    /// One value for all the code between the same two statements.
    std::uint32_t between(Sid name, std::uint32_t at) const;

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_USES_HPP
