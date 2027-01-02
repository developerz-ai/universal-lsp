// The order in which a class asks what it is built on for a member it does not write, as its
// language has it, and which of its bases may hide what a later one has.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_BASE_ORDER_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_BASE_ORDER_HPP

#include "analysis/support/strings.hpp"
#include "lookup.hpp"
#include "tri.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// Whether a class of file `derived` inherits `member` in Java, Kotlin and Scala: JLS 8.4.8, no
/// private one, nor one of another package that says no more.
bool inherits_jvm(const FileRecord& derived, const FileRecord& declaring, std::uint32_t member);
/// Whether an inherited `member` stands for the property that a parameter of a C# record makes: not
/// a private or a static one, nor an interface's.
bool supplies_property(const FileRecord& declaring, std::uint32_t member);

/// Of the bases of `owner`. Outlived by the lookup.
class BaseOrder {
public:
    BaseOrder(Lookup& lookup, SymRef owner) : in_(lookup), owner_(owner) {}

    /// Who asks: a use of the class, or `super.open()` and PHP's `parent::open()` in it.
    enum class For : std::uint8_t { use, super };

    /// The first that is asked first: the mixins of a Dart class from the last, before the class
    /// it extends; a trait that a PHP class uses, before the class, and no trait for `parent`.
    std::vector<BaseRow> rows(For what = For::use) const;

    /// Whether base `row`, which is not here or is built on what is not, may have a member that
    /// goes before the one that a later base has. Not where a class that gets one from each has to
    /// write its own: two interfaces of Java, two protocols of Swift. It has not where the one is
    /// built on the other, and that a library's never is: it may be where that base is one here.
    bool hides(BaseRow row) const;

    /// What a base has of the member that is asked for; nullopt: not known.
    using MembersOf = std::function<std::optional<std::vector<SymRef>>(SymRef base)>;

    /// `found`, which a base has of an interface's, or what one of the bases `later` has in its
    /// place, which is built on that interface: of `interface Near extends Mix` a `class Till
    /// implements Mix, Near` has Near's, and so has one that `extends Low implements Near` with a
    /// Low that has it of Mix. nullopt: a base that is one of several here may be built on it, and
    /// `found` is behind it (Workspace::behind).
    std::optional<std::vector<SymRef>> most_derived(std::span<const BaseRow> later,
                                                    std::vector<SymRef> found,
                                                    const MembersOf& members_of) const;

    /// Whether `members`, those of base `row`, are what a mixin or trait only asks the class for
    /// that has it: `abstract function open()`. What it inherits elsewhere is meant.
    bool asks(BaseRow row, const std::vector<SymRef>& members) const;

    /// Scala: member `name` in the classes that `owner` is built on, the last trait first and each
    /// class once, behind all that are built on it. One that is written goes before one that a
    /// trait asks for. `refused`: what the class itself has, which cannot take the call. nullopt:
    /// one that is not here may have it, or may have it again (hidden()).
    std::optional<std::vector<SymRef>> linear(std::string_view name, extract::RefContext context,
                                              bool static_only, std::vector<SymRef> refused,
                                              For what = For::use) const;

    /// Whether `owner` is built on a class that is not here and is called something with `suffix`,
    /// as C#'s attributes are: maybe where another one is not here, or a part of `owner`.
    Tri built_on_library(std::string_view suffix) const;

private:
    /// The classes `owner` is built on, as linear() asks them.
    struct Line {
        struct Class {
            SymRef is;
            bool open = false; ///< Something that it is built on is not here.
        };

        /// A base that is not here, which row `row` of `of` names: it goes before the last `front`
        /// of the classes.
        struct Gone {
            SymRef of;
            BaseRow row{};
            std::size_t front = 0;
        };

        std::vector<Class> classes;
        std::vector<Gone> gone;
    };

    Line line() const;
    BaseRef named(const Line::Gone& gone) const;
    /// Whether base `row` of `cls`, which is not proven, may be a type that is here: several are
    /// called so.
    bool may_be_here(SymRef cls, BaseRow row) const;
    /// Whether base `row` may be built on any type here: it, or what it is built on, is one of
    /// several that are here.
    bool leads_past(BaseRow row) const;
    /// Whether a trait that is not here may have `members`, those of class `at` of `line` that are
    /// called `name`, again and go before it.
    bool hidden(const Line& line, std::size_t at, const std::vector<SymRef>& members,
                std::string_view name, extract::RefContext context, For what) const;
    /// All of them say `override`.
    bool all_override(const std::vector<SymRef>& members) const;
    /// No body says what any of them does.
    bool unwritten(const std::vector<SymRef>& members) const;
    /// Adds what `cls` is built on, the furthest first. `seen`: whether each is open.
    bool add(SymRef cls, int depth, FlatMap<std::uint64_t, bool>& seen, Line& out) const;

    Lookup& in_;
    SymRef owner_;
};

/// Whether a base that is not here still leaves a guess: what the bases behind it have.
bool guesses_past(std::string_view language);

/// `o`, or where it is nothing the members `name` that the reference passed over
/// (Workspace::behind): guesses.
Outcome or_behind(Workspace& ws, Outcome o, std::string_view name);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_BASE_ORDER_HPP
