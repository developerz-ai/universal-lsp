// Ruby's part of a lookup: the ancestors of a class in Ruby's order, what a call on
// self, on a class or of `super` reaches through them, and the constants they hold.
//
// Here: what asks a Ruby class or module for its ancestors or for what includes it, and
// what is kept of their answers from one reference of a file to the next. The order a
// name is looked for in, and what a receiver is, are Lookup's (lookup.hpp), for Ruby too.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUBY_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUBY_LOOKUP_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <map>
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

/// Several entries for one Ruby constant are a reopened module or class: keeps the one in
/// Zeitwerk's file for the constant, its home (ruby_constants.cpp).
void prefer_zeitwerk(const Workspace& ws, std::string_view constant, std::vector<SymRef>& refs);

class RubyLookup {
public:
    explicit RubyLookup(Lookup& lookup);

    // ruby_methods.cpp
    /// Lookup::find_member() for Ruby.
    std::optional<std::vector<SymRef>> member(SymRef owner, std::string_view name,
                                              extract::RefContext context);
    /// A bare call in `owner`; `on_class`: in a `def self.f`.
    Outcome self_call(SymRef owner, std::string_view name, extract::RefContext context,
                      bool on_class);
    /// `o`, what `receiver.name` gave: an instance method is no answer on a class.
    void class_call(std::string_view receiver, Outcome& o) const;
    /// `cls` or a superclass may have a `new` from `extend M` (facts.scm).
    bool extended(SymRef cls, int depth = 0);

    // ruby_ancestors.cpp
    /// `super` in the method `name` of `owner`.
    Outcome super_call(SymRef owner, std::string_view name, bool on_class);

    /// What the method `name` of class `owner` overrides: the first one behind it in the
    /// order of its ancestors, one that is not here or not.
    Outcome overridden(SymRef owner, std::string_view name, bool on_class);

    // ruby_constants.cpp
    /// `found` in `owner`, and where an ancestor of it may not be there (`include M if x`),
    /// what the lookup finds past the class too, neither certain.
    Outcome maybe_past(SymRef owner, std::string_view text, extract::RefContext context,
                       std::uint32_t enclosing, std::vector<SymRef> found);
    /// `path::name` through the ancestors of the class around it.
    Outcome inherited_path(std::string_view path, std::string_view name,
                           extract::RefContext context, std::uint32_t enclosing);

private:
    /// What asking ancestors for a method gives.
    struct Answer {
        std::vector<SymRef> found; // the first to have it, and what may stand before that
        bool sure = false;         // one has it whatever is loaded
        bool doubt = false;        // more than one may, or one that is not here
        bool unseen = false;       // one asked is not here, and is an ancestor for certain
    };

    /// What a bare call can mean, and what each module asked so far said.
    struct Self {
        std::vector<SymRef> found;
        FlatMap<std::uint64_t, bool> seen; // file << 32 | def
        bool doubt = false;                // doubts_ has one of them
    };

    using Question = std::tuple<Sid, FileId, std::uint32_t, extract::RefContext>;

    const FileRecord& rec(FileId file) const { return ws_.records[file]; }

    // ruby_ancestors.cpp
    /// `owner` among its ancestors: what it prepends, itself, what it includes, then its
    /// superclass's.
    const RubyAncestors& ancestors(SymRef owner, int depth = 0);
    /// Puts the modules of base rows `rows` of `file` around `order`, whose first is the
    /// class itself; `above`: its superclass's ancestors, which it adds none of again.
    void mix_in(FileId file, std::span<const BaseRow> rows, const RubyAncestors& above,
                RubyAncestors& order, int depth = 0);
    /// Asks `order` for `name`; `on_class`: of the classes in it, a `def self.name` or none.
    Answer first(std::span<const RubyAncestor> order, std::string_view name,
                 extract::RefContext context, std::optional<bool> on_class = {});
    void class_super(SymRef owner, std::string_view name, Answer& out);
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

    // What this file's lookups have asked, and what each said.
    FlatMap<Question, std::optional<std::vector<SymRef>>> members_;
    std::set<Question> doubts_; // a module that is not here may stand before the answer
    std::map<std::uint64_t, RubyAncestors> order_; // file << 32 | def
    std::set<Question> open_;                      // a guarded base's only: may be none
    StringMap<std::vector<SymRef>> top_;           // past a guarded base: what a name finds
    FlatMap<std::uint32_t, bool> unpinned_; // a class of this file -> a base may hold any name
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUBY_LOOKUP_HPP
