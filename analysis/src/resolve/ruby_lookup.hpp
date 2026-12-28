// Ruby's part of a lookup: the ancestors of a class in Ruby's order, what a call on
// self, on a class or of `super` reaches through them, and the constants they hold.
//
// Here: what asks a Ruby class or module for its ancestors or for what includes it, and
// what is kept of their answers from one reference of a file to the next. The order a
// name is looked for in, and what a receiver is, are Lookup's (lookup.hpp), for Ruby too.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUBY_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUBY_LOOKUP_HPP

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "autoload.hpp"
#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <tuple>
#include <vector>

namespace ulsp::analysis::resolve {

class Lookup;

/// One Ruby asks for a method, in its order.
struct RubyAncestor {
    SymRef ref{.file = 0, .def = extract::kNone}; // no definition: one that is not here
    bool maybe = false;                           // under a condition (`include M if x`)

    bool known() const { return ref.def != extract::kNone; }
};

using RubyAncestors = std::vector<RubyAncestor>;

/// Written as a constant is: `Foo`, never `foo`.
inline bool ruby_constant(std::string_view name) noexcept {
    return !name.empty() && name.front() >= 'A' && name.front() <= 'Z';
}

/// What constants are looked up in.
inline bool class_like(extract::DefKind kind) noexcept {
    return kind == extract::DefKind::class_ || kind == extract::DefKind::module;
}

class RubyLookup {
public:
    explicit RubyLookup(Lookup& lookup);

    // ruby_methods.cpp
    /// Reference `ref` is what is asked for from here on. A class and its instances each
    /// have a method of their own called `call`: `Repo.call` and a bare one in a `def
    /// self.f` are the class's, `Repo.new.call` and one in a `def f` an instance's.
    void ask(std::uint32_t ref);

    /// The same of a receiver whose type is known: of the class `itself`, or an instance.
    void ask_of(bool itself) { on_class_ = itself; }

    /// Of methods one owner has under one name, the ones what was asked of has: all of
    /// them where it is not known, or where it has none of its own.
    void keep_asked(std::vector<SymRef>& found) const;
    /// `o`, what a bare call gave: a class method is no answer in an instance's.
    void instance_call(Outcome& o) const;
    /// Lookup::find_member() for Ruby.
    std::optional<std::vector<SymRef>> member(SymRef owner, std::string_view name,
                                              extract::RefContext context);
    /// A bare call in `owner`; `on_class`: in a `def self.f`.
    Outcome self_call(SymRef owner, std::string_view name, extract::RefContext context,
                      bool on_class);
    /// `o`, what reference `ref`, `receiver.name`, gave: an instance method is no answer on a
    /// class, but on one that makes an instance for it (plugin.lua `actions`).
    void class_call(std::uint32_t ref, std::string_view receiver, Outcome& o);
    /// `cls` or a superclass may have a `new` from `extend M` (facts.scm).
    bool extended(SymRef cls, int depth = 0);

    // ruby_ancestors.cpp
    /// `super` in the method `name` of `owner`.
    Outcome super_call(SymRef owner, std::string_view name, bool on_class);

    /// What the method `name` of class `owner` overrides, and whether for certain: the first
    /// one behind it in the order of its ancestors, whether one before that is not here, and
    /// those that may come between.
    std::vector<std::pair<SymRef, bool>> overridden(SymRef owner, std::string_view name,
                                                    bool on_class);

    // ruby_autoload.cpp
    /// Several entries for one constant are a reopened module or class: keeps the one in the
    /// file the constant's name spells, its home (autoload.hpp). All, where two have such a file,
    /// or where a `require` finds it and one is a class and one a module.
    void prefer_home(std::string_view constant, std::vector<SymRef>& found);
    /// The constant `name` of the top level, where neither the nesting around `enclosing` nor
    /// an ancestor has one, by its place in the program: autoloaded from the one file that
    /// place names. None: no such file, two, or what is nearer may have one.
    Outcome autoloaded(Sid name, extract::RefContext context, std::uint32_t enclosing);
    /// `constant`, of the top level, may be a library's, or hidden by one: `Money` where a gem
    /// is called that, `Customer` in a `module Stripe` that a gem has too.
    bool library_may_have(std::string_view constant, std::uint32_t enclosing);
    /// `file` is of another gem's tests (Autoload), and nothing here requires it.
    bool unseen_test(FileId file) const;
    /// `name` of `path`, as `::path.name` says it: from the top level, whatever is nearer.
    /// `is_path`: joined by a `::`. An empty path: `::name` itself.
    Outcome rooted(std::string_view path, bool is_path, std::string_view name,
                   extract::RefContext context);
    /// `enclosing` is in a module that a library defines too.
    bool in_library(std::uint32_t enclosing);

    // ruby_associations.cpp
    /// Reference `ref`, of an association, to a class as Rails looks one up: by the whole name
    /// of the model, from the inside out, whatever is written around it.
    Outcome associated(std::uint32_t ref);
    /// What `name` of an instance of `in` gives, a class of this file, where an association of
    /// one is called so: `belongs_to :cart` a Cart.
    std::optional<TypeIn> associated_type(const TypeIn& in, std::string_view name);

    // ruby_blocks.cpp
    /// The method `name` that is in no class and that a bare call at Lookup::at_ sees: the one of
    /// the innermost example group around it, else of the file. Not certain where a nested
    /// group has another that may run instead, or where the call is in a class.
    Outcome of_a_block(Sid name, std::uint32_t enclosing);

    /// `o`, what a bare call gave: a guess where the blocks around it, which are given to the
    /// methods `given`, may run on another object, and in the body of a class where it is an
    /// instance's method.
    void bare_call(Outcome& o, std::string_view given);

    /// Whether a bare call may run on another object than the method around it does, for one of
    /// the methods `given`, which the blocks around it are given to, runs its block on one:
    /// `get "/"` in `routes.draw do ... end`.
    bool on_another(std::string_view given);

    /// `m` is private, and what is asked for is called on something: Ruby refuses it.
    bool refuses(SymRef m) const {
        const auto& defs = rec(m.file).surface().defs;
        return on_a_value_ && defs.kind[m.def] == extract::DefKind::method &&
               defs.visibility[m.def] == extract::Visibility::private_;
    }

    // ruby_constants.cpp
    /// `found` in `owner`, and where an ancestor of it may not be there (`include M if x`),
    /// what the lookup finds past the class too, neither certain.
    Outcome maybe_past(SymRef owner, std::string_view text, extract::RefContext context,
                       std::uint32_t enclosing, std::vector<SymRef> found);
    /// `path::name` through the ancestors of the class around it.
    Outcome inherited_path(std::string_view path, std::string_view name,
                           extract::RefContext context, std::uint32_t enclosing);
    /// What the top level has under `path::name`. Asked once per file.
    const std::vector<SymRef>& top_path(std::string_view path, std::string_view name,
                                        extract::RefContext context);

private:
    // ruby_constants.cpp
    /// A base of `owner` that the workspace has a class of its name for, but none proven, may be
    /// one that holds the constant.
    bool unproven_base_may_hold(SymRef owner, std::string_view name);

    // ruby_built_on.cpp
    /// What the bases of a class of this file may be, by their names; `anything`: one of them
    /// may be a class that nothing here has read.
    struct Bases {
        std::vector<RubyBuiltOn*> called;
        bool anything = false;
    };

    const Bases& bases_of(std::uint32_t owner);
    /// What is called `name`, with all it may be built on.
    RubyBuiltOn& built_on(std::string_view name);
    void walk_built_on(Sid name, RubyBuiltOn& out);
    /// Whether `owner`, a class of this file, may have a constant `name` from one of those.
    bool any_may_hold(std::uint32_t owner, std::string_view name);
    /// Whether `base`, written in `file`, may be the constant `value` (`Base = Other::Base`):
    /// which class that is, nothing here has read. One that a class inherits is not asked here.
    bool may_be_base(SymRef value, const BaseRef& base, FileId file) const;
    /// Whether it may be one of `values`; else adds to `holders` what has those that a class may
    /// inherit.
    bool weigh_constants(std::span<const SymRef> values, const BaseRef& base, FileId file,
                         std::vector<Sid>& holders) const;

    // ruby_autoload.cpp
    /// The one of `found` whose file is the constant's home for this one, as surely as `least`.
    std::optional<SymRef> home_of(std::string_view constant, std::span<const SymRef> found,
                                  Autoload::Home least);
    // ruby_associations.cpp
    /// Whether `cls` is built on one of `wanted`, spelled whole: `ActiveRecord::Base`. One that is
    /// not here is known by its name alone.
    bool built_on_one(SymRef cls, const std::vector<std::string>& wanted);

    /// The superclass of a class: one of those `wanted`, or the classes here that it may be.
    struct Above {
        bool wanted = false;
        std::vector<SymRef> classes;
    };

    Above superclass(SymRef cls, const std::vector<std::string>& wanted);
    /// The classes `whole` of the top level, where none is proven to be what a class called
    /// `inside` says by it. Nothing: a nearer one, or one that is no class, may be.
    std::optional<std::vector<SymRef>> called(const std::string& whole, std::string_view inside);

    // ruby_methods.cpp
    /// class_call() for a class by its name: `o` may be one of its instances'.
    void of_the_class(Outcome& o);

    // ruby_actions.cpp
    /// `UserMailer.welcome(user)`, and behind `UserMailer.with(...)`: the instance's method, where
    /// the class is one of the plugin's `actions`.
    void action_call(std::uint32_t ref, std::string_view receiver, Outcome& o);
    /// The class that is called there, by its name; "" for what no name says.
    std::string_view called_class(std::uint32_t ref, std::string_view receiver,
                                  const std::vector<std::string>& through) const;

    /// What asking ancestors for a method gives.
    struct Answer {
        std::vector<SymRef> found; // the first to have it, and what may stand before that
        bool sure = false;         // one has it whatever is loaded
        bool doubt = false;        // more than one may, or one that is not here
        bool unseen = false;       // one asked is not here, and is an ancestor for certain
        /// All of `found` is of a class where another file opens it again, and nothing
        /// after that has the name.
        bool again = false;
    };

    /// Bases of one class that one file has, in its order.
    struct Mixins {
        FileId file = 0;
        std::vector<BaseRow> rows;
    };

    /// What a bare call can mean, and what each module asked so far said.
    struct Self {
        std::vector<SymRef> found;
        FlatMap<std::uint64_t, bool> seen; // file << 32 | def
        bool doubt = false;                // doubts_ has one of them
    };

    using Question =
        std::tuple<Sid, FileId, std::uint32_t, extract::RefContext, std::optional<bool>>;

    /// `name` in `owner`, asked as `ref` is (ask).
    Question question(std::string_view name, SymRef owner, extract::RefContext context);

    /// Whether `m` is a method of the side that was not asked: `def self.f`, or `def f`.
    bool other_side(SymRef m) const {
        const auto& there = rec(m.file);
        return on_class_ && m.def != extract::kNone &&
               there.surface().defs.kind[m.def] == extract::DefKind::method &&
               there.is_static(m.def) != *on_class_;
    }

    /// Demotes a certain answer that is a class's method of the side not asked.
    void doubt_other_side(Outcome& o) const;

    /// Lookup::direct_members; a class's, of the side asked alone. What a module gives who
    /// extends it is no question of sides: its `def f` is the class's own then.
    std::vector<SymRef> own_methods(SymRef owner, std::string_view name,
                                    extract::RefContext context);

    const FileRecord& rec(FileId file) const { return ws_.records[file]; }

    // ruby_ancestors.cpp
    /// `owner` among its ancestors: what it prepends, itself, what it includes, then its
    /// superclass's.
    const RubyAncestors& ancestors(SymRef owner, int depth = 0);
    /// The bases of every body of `owner`, or of its `singleton` class, and what is mixed
    /// into it from outside (`C.prepend(M)`), by file; those of its own file first.
    std::vector<Mixins> mixed_into(SymRef owner, bool singleton);
    /// Whether a module is asked before the class itself.
    bool prepended(SymRef owner, bool singleton);
    /// Puts the modules of `mixins` around `self` in `order`; `above`: its superclass's
    /// ancestors, which it adds none of again. Those of another file than `self`'s may
    /// not be there: it may be another program's, or a test's.
    void mix_in(SymRef self, const Mixins& mixins, const RubyAncestors& above, RubyAncestors& order,
                int depth = 0);
    /// The class's own: its singleton class's modules, around the class itself.
    RubyAncestors singleton_order(SymRef owner);
    /// What `owner` has under `name` where another file opens it again.
    std::vector<SymRef> opened_again(SymRef owner, std::string_view name,
                                     extract::RefContext context);
    /// Asks `order` for `name`; `on_class`: of the classes in it, a `def self.name` or none.
    Answer first(std::span<const RubyAncestor> order, std::string_view name,
                 extract::RefContext context, std::optional<bool> on_class = {});
    /// What `name` is for the class `owner` after its own methods, and with them where
    /// `itself` is true.
    void class_methods(SymRef owner, std::string_view name, bool itself, Answer& out);
    // ruby_methods.cpp
    /// Adds what has a name and includes `module`; false when something without
    /// one does, or too much does.
    bool includers_of(SymRef module, std::vector<SymRef>& includers);
    /// Adds what `name` is on an `owner`, and on everything that includes it;
    /// true when each of those has one and all are known.
    bool on_self(SymRef owner, std::string_view name, extract::RefContext context, int depth,
                 Self& self);

    Lookup& lookup_;
    Workspace& ws_;
    const FileRecord& self_;
    std::optional<bool> on_class_; // ask()
    bool on_a_value_ = false;      // ask(): a receiver is written, and it is not `self`
    std::unique_ptr<extract::BlockScopes> blocks_; // read when a bare call first asks

    // What this file's lookups have asked, and what each said.
    FlatMap<Question, std::optional<std::vector<SymRef>>> members_;
    std::set<Question> doubts_; // a module that is not here may stand before the answer
    std::map<std::uint64_t, RubyAncestors> order_; // file << 32 | def
    std::map<std::pair<std::uint64_t, bool>, bool> prepended_;
    std::set<Question> open_;                 // a guarded base's only: may be none
    StringMap<std::vector<SymRef>> top_;      // past a guarded base: what a name finds
    FlatMap<std::uint32_t, bool> unpinned_;   // a class of this file -> a base may hold any name
    std::map<std::uint32_t, Bases> bases_of_; // by class of this file
    std::optional<std::vector<std::uint32_t>> named_; // its associations of one, by reference
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUBY_LOOKUP_HPP
