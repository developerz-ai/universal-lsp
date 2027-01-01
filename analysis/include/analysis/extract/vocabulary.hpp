// The kinds and contexts extraction speaks, with their capture-name spellings.
// One table each, so query validation, extraction and the golden dumps can
// never disagree on a name. The kinds of a definition are the plugin API's
// (engine/plugin/definition_kinds.hpp).
#ifndef ULSP_ANALYSIS_EXTRACT_VOCABULARY_HPP
#define ULSP_ANALYSIS_EXTRACT_VOCABULARY_HPP

#include "analysis/extract/rules.hpp"
#include "engine/plugin/definition_kinds.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::extract {

/// What a kind is, for whoever asks no more than that. The switches below have no
/// `default`: a kind added to the list compiles only once each has its answer for
/// it. Ask these, never a list of kinds of your own (scripts/lint/kind-lists.ts).
enum class KindRole : std::uint8_t { space, type, callable, value, macro, section, route };

constexpr KindRole role_of(DefKind kind) noexcept {
    switch (kind) {
    case DefKind::module:
        return KindRole::space;
    case DefKind::class_:
    case DefKind::struct_:
    case DefKind::interface:
    case DefKind::enum_:
    case DefKind::type:
        return KindRole::type;
    case DefKind::function:
    case DefKind::method:
        return KindRole::callable;
    case DefKind::enum_member:
    case DefKind::constant:
    case DefKind::variable:
    case DefKind::field:
        return KindRole::value;
    case DefKind::macro:
        return KindRole::macro;
    case DefKind::section:
        return KindRole::section;
    case DefKind::route:
        return KindRole::route;
    }
    return KindRole::section;
}

/// A type can be written by this name: `Repo` in `repo: Repo`.
constexpr bool names_type(DefKind kind) noexcept {
    return role_of(kind) == KindRole::type;
}

/// The name is one of a value, `Till` in `Till.open()`. TypeScript's interface and alias are types
/// alone, and beside one of them the name still means the value called so.
constexpr bool names_value(DefKind kind) noexcept {
    switch (kind) {
    case DefKind::module:
    case DefKind::class_:
    case DefKind::struct_:
    case DefKind::enum_:
    case DefKind::function:
    case DefKind::method:
    case DefKind::enum_member:
    case DefKind::constant:
    case DefKind::variable:
    case DefKind::field:
        return true;
    case DefKind::interface:
    case DefKind::type:
    case DefKind::macro:
    case DefKind::section:
    case DefKind::route:
        return false;
    }
    return false;
}

/// What is defined in it is reached through it: a type, or a module.
constexpr bool owns_members(DefKind kind) noexcept {
    return names_type(kind) || role_of(kind) == KindRole::space;
}

constexpr bool callable(DefKind kind) noexcept {
    return role_of(kind) == KindRole::callable;
}

/// The languages where `join/1` and `join/2` are two functions: how many arguments one takes is
/// part of its name. HEEx is written in Elixir.
constexpr bool named_by_arity(std::string_view language) noexcept {
    return language == "elixir" || language == "erlang" || language == "heex";
}

/// Among what the blocks around a bare call of Ruby are given to: a method of `self`, which may
/// run it on an instance of the class (`setup do ... end`).
inline constexpr std::string_view kOwnBlock = "&";

/// Ruby's own that run a block on what they are called on: `mapper.instance_exec { get "/" }`.
constexpr bool ruby_evaluates(std::string_view method) noexcept {
    return method == "instance_eval" || method == "instance_exec" || method == "class_eval" ||
           method == "class_exec" || method == "module_eval" || method == "module_exec";
}

constexpr bool holds_value(DefKind kind) noexcept {
    return role_of(kind) == KindRole::value;
}

/// Precedence when two patterns of one query claim a definition: the one that says
/// more wins, whichever comes first in the file. `class_declaration` is a class, and
/// one with the token `enum` is an enum.
int def_kind_rank(DefKind kind) noexcept;

enum class RefContext : std::uint8_t {
    call,
    read,
    write,
    type,
    import,
    inherit,
    instantiate,
    decorate,
    /// A name that is a constant by its spelling (Ruby `GET`, `Rack::GET`): a
    /// class, a module or a constant value, never the method of that name.
    constant,
    /// A macro, where macros have names of their own: Rust's `m!()`, never the function of
    /// that name, and a name the C preprocessor asks about (`#ifdef X`, `defined(X)`,
    /// `#undef X`), whatever else is called that.
    macro,
    /// A class a framework reads out of another name (Rails' `has_many :bars`), or out of a
    /// string (`class_name: "Foo::Bar"`): what the member that makes holds.
    association,
};

/// `named`: only the name of the definition says that it is a test, so it is one where the path of
/// its file says so too (index::path_flags).
/// `provider`: no test, a function whose result a framework hands to whoever takes its name
/// (pytest's fixtures); `everywhere`: also to those that do not (`autouse=True`).
/// `titled`: a test that is a definition by its title (@test.title), text for whoever reads it and
/// a name to nobody: no reference ever means it (titled_tests()).
enum class TestKind : std::uint8_t { test, suite, named, provider, everywhere, titled };

/// Whether a runner starts it: no suite, and nothing that a name alone calls a test.
constexpr bool runs(TestKind kind) noexcept {
    return kind == TestKind::test || kind == TestKind::titled;
}

constexpr bool provides(TestKind kind) noexcept {
    return kind == TestKind::provider || kind == TestKind::everywhere;
}

/// `@route.<part>`: what a route is made of (rules.hpp).
inline constexpr std::array<std::string_view, 19> route_captures{
    "part",       "path",   "path.whole", "path.piece", "method", "handler", "on",
    "controller", "action", "only",       "except",     "prefix", "binds",   "mounts",
    "module",     "rails",  "chain",      "router",     "block"};

std::string_view to_string(DefKind kind) noexcept;
std::string_view to_string(RefContext context) noexcept;
std::string_view to_string(Visibility visibility) noexcept;
std::string_view to_string(TestKind kind) noexcept;
/// Name of one modifier bit (`modifier::async_` -> "async"); empty for a non-bit.
std::string_view modifier_name(Modifiers bit) noexcept;

/// The kind spelled `name`; nullopt for a word that is none.
std::optional<DefKind> def_kind_named(std::string_view name) noexcept;

/// `definition.<suffix>` -> kind; nullopt for an unknown suffix.
std::optional<DefKind> def_kind_from_capture(std::string_view suffix) noexcept;

/// `reference.<suffix>` -> context, tags.scm aliases included. `class` is
/// resolved per node by the extractor and reported here as `type`.
std::optional<RefContext> ref_context_from_capture(std::string_view suffix) noexcept;

/// Precedence when two captures claim one reference: the more specific wins.
int ref_context_rank(RefContext context) noexcept;

/// How a class has a base: as its superclass (and any base with no kind of its own), or `included`:
/// a PHP trait, a Dart mixin, what Java `implements`, and in Ruby a module by one of the calls that
/// add one. The last two are its singleton class's: `extend M`, and `prepend M` in `class << self`,
/// which is asked before the class's own methods.
enum class Mixin : std::uint8_t { none, included, prepended, extended, extended_first };
inline constexpr std::uint8_t kMixinListed = 1U << 7U;
/// Beside it in Refs::mixin (Refs::base_is_value, Refs::checked_against).
inline constexpr std::uint8_t kBaseValue = 1U << 6U;
/// Beside it of a base that a class of PHP or Dart `implements`: it has no body for a member.
inline constexpr std::uint8_t kImplemented = 1U << 5U;

constexpr bool of_singleton_class(Mixin mixin) noexcept {
    return mixin == Mixin::extended || mixin == Mixin::extended_first;
}

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_VOCABULARY_HPP
