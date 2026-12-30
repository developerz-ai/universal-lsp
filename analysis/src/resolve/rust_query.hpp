// One Rust path question and the ones it asks in turn: rust_paths.cpp answers
// what a name is, rust_places.cpp where a module stands.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_QUERY_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_QUERY_HPP

#include "lookup.hpp"
#include "rust_paths.hpp"
#include "rust_uses.hpp"

#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// One question and the ones it asks in turn. A re-export that leads back to a
/// question still open adds nothing to it but what is declared there.
class RustPaths::Query {
public:
    Query(RustPaths& paths, RustTrace& trace) : paths_(paths), ws_(paths.ws_), trace_(&trace) {}

    RustFound item(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   bool glob = false);
    /// The same where something else may be meant too: `open` as well where `in` has not the
    /// name, or is written `again` and one of it may lack it, and may show one not seen here.
    RustFound one_of(const RustSpace& in, std::string_view name, RustNeed need,
                     const RustSpace& from, bool by_glob, bool again);
    /// That of all of `modules`, any of which a path may mean; `others`: and more than one thing.
    RustFound in_each(std::span<const SymRef> modules, bool others, std::string_view name,
                      RustNeed need, const RustSpace& from, bool by_glob);
    RustFound path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                   std::string_view binds);
    RustFound walk(RustFound start, std::span<const std::string> rest, RustNeed need,
                   const RustSpace& from);
    RustFound through(FileId file, const RustUse& use, std::string_view name, RustNeed need);
    RustFound shown(RustFound modules, const RustSpace& from, std::string_view name, RustNeed need);
    RustFound files(FileId file, const RustUse& use, const std::optional<RustFound>& start);
    RustFound used(const RustSpace& from, const RustUse& use, RustNeed need);

    RustFound textual(FileId file, std::string_view name, std::uint32_t at) {
        ModWalk walk;
        return textual(file, name, at, walk);
    }

    RustFound macros_of_crates(FileId file, std::string_view name);
    RustFound crate_named(const RustSpace& from, std::string_view name);
    /// The crate that the manifest of `from` calls `name`; and what `use`, an `extern crate` of
    /// `from`, names.
    RustFound by_manifest(const RustSpace& from, std::string_view name);
    RustFound extern_crate(const RustSpace& from, const RustUse& use);
    bool may_be_crate(const RustSpace& from, std::string_view name);
    /// `start`, what `name` is in `from`, and the crate of the name where a build may leave
    /// that out.
    RustFound or_crate(RustFound start, const RustSpace& from, std::string_view name);

    RustHands hands(FileId file, std::uint32_t call);

    /// Keeps the answers for later questions; not those a cycle or the limit cut
    /// short, which are this question's alone.
    void keep();

private:
    [[nodiscard]] const FileRecord& rec(FileId file) const { return ws_.records[file]; }

    [[nodiscard]] RustSpace space_of(SymRef ref) const {
        const auto& facts = rec(ref.file).surface();
        return {ref.file, ref.def == extract::kNone
                              ? std::string{}
                              : std::string(facts.str(facts.defs.qualified_name[ref.def]))};
    }

    [[nodiscard]] SymRef ref_of(const RustSpace& space) const;

    /// How the one asking stands to a module: inside it (RustLayout::inside), of its
    /// crate (same_crate), asking by a glob, which shows what it sees alone.
    struct Asker {
        RustSees inside = RustSees::yes;
        RustSees crate = RustSees::yes;
        bool glob = false;
    };

    /// A question asked, and its answer; while there is none, what is declared there, which
    /// a `use` that starts at the name itself is told (`mod a; pub use a::a;`).
    struct Open {
        std::optional<Answer> answer;
        RustFound declared;
        bool cut = false; // by a cycle or the limit: of this question alone, as what is made of it
    };

    RustFound look(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   const Asker& asker, Open& open);
    /// Some `use` of `in` binds `name` to an item of the workspace that is no `need`: a
    /// function beside the module of its name.
    bool bound_as_other(const RustSpace& in, std::string_view name, RustNeed need,
                        const RustSpace& from, const Asker& asker);
    /// Whether `asker` sees an item of that visibility. A path that compiles names what
    /// it sees: within one crate it is taken at its word, a glob is not.
    static RustSees seen(extract::Visibility visibility, const Asker& asker);
    RustFound declared(const RustSpace& in, std::string_view name, RustNeed need,
                       const Asker& asker);
    /// `out` has something that is `built` so.
    static void note(RustHands built, RustFound& out);
    /// A macro is called among the items of `in` that may write any item there.
    bool writes_items(const RustSpace& in);
    /// Or it has the glob of a crate.
    bool unseen_items(const RustSpace& in);

    /// What `ask` says of `key`, asked once for all questions: `known` keeps it with what it read.
    /// Not what a cycle or the limit cut short, which is this question's alone.
    template <class Known, class Key, class Ask>
    auto once(Known& known, const Key& key, const Ask& ask) {
        if (const auto it = known.find(key); it != known.end()) {
            trace_->add(it->second.second);
            return it->second.first;
        }
        RustTrace trace;
        auto* const around = std::exchange(trace_, &trace);
        const bool cut = std::exchange(cut_, false);
        const auto said = ask();
        trace_ = around;
        trace_->add(trace);
        if (!cut_) {
            known.emplace(key, std::pair{said, std::move(trace)});
        }
        cut_ = cut_ || cut;
        return said;
    }

    // rust_given.cpp
    /// Whether the build may leave `row` of `file` out: FileRecord::rust_conditional, with
    /// the macro asked where it is given to one; or whether that is not known.
    RustHands built(FileId file, std::uint32_t row);
    RustHands built(FileId file, const RustUse& use);
    /// hands() of the macro `call` names alone.
    RustHands hands_alone(FileId file, std::uint32_t call);
    RustHands asked(FileId file, std::uint32_t call);

    // rust_macros.cpp
    /// One walk along the `mod`s between files: each place it read, once, whichever files
    /// name each other, and how many files it is in.
    struct ModWalk {
        static constexpr std::size_t max_depth = 128; // nobody nests modules like this
        std::set<std::pair<FileId, std::uint32_t>> read;
        std::size_t depth = 0;
    };

    RustFound textual(FileId file, std::string_view name, std::uint32_t at, ModWalk& walk);
    /// The macro `name` that `#[macro_export]` puts at the root of the crate of `root`.
    void exported(FileId root, std::string_view name, RustFound& out);
    /// The macros `name` of `file` in textual scope at byte `at`, the last one written
    /// first, those of its `#[macro_use]` modules among them.
    RustFound written(FileId file, std::string_view name, std::uint32_t at, ModWalk& walk);
    RustFound imported(const RustSpace& in, std::string_view name, RustNeed need,
                       const RustSpace& from, RustSees inside, bool through_globs);
    /// RustLayout::sees, and what it read: the modules that declare either file.
    RustSees sees(const RustSpace& from, const RustSpace& in, std::string_view restriction);
    /// What an answer that places `file` in its crate read: the `mod`s on its way.
    void depend_on_place(FileId file);
    RustFound root(const RustSpace& from);
    RustFound parent(const RustSpace& space);
    std::vector<SymRef> module_at(std::string_view dir, const std::optional<RustCrate>& crate,
                                  std::string_view name);

    RustPaths& paths_;
    Workspace& ws_;
    RustTrace* trace_; // of the innermost question being answered
    std::map<Key, Open> open_;
    std::set<std::pair<FileId, std::uint32_t>> calls_; // whose macro is being asked
    int depth_ = 0;
    bool cut_ = false;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_QUERY_HPP
