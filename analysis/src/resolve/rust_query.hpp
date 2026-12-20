// One Rust path question and the ones it asks in turn: rust_paths.cpp answers
// what a name is, rust_places.cpp where a module stands.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_QUERY_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_QUERY_HPP

#include "lookup.hpp"
#include "rust_paths.hpp"
#include "rust_uses.hpp"

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// One question and the ones it asks in turn. A re-export that leads back to a
/// question still open adds nothing to it.
class RustPaths::Query {
public:
    Query(RustPaths& paths, RustTrace& trace) : paths_(paths), ws_(paths.ws_), trace_(&trace) {}

    RustFound item(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   bool glob = false);
    RustFound path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                   std::string_view binds);
    RustFound walk(std::vector<SymRef> at, std::span<const std::string> rest, RustNeed need,
                   const RustSpace& from);
    RustFound through(FileId file, const RustUse& use, std::string_view name, RustNeed need);
    RustFound files(FileId file, const RustUse& use);

    RustFound spaces(FileId file, const RustUse& use) {
        return path({file, use.space}, use.path, std::nullopt, {});
    }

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
    /// `from`: the module asking; `inside`: RustLayout::inside(from, in).
    RustFound look(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   RustSees inside, bool glob);
    /// `conditional`: some of what it adds is under an `#[cfg]`, or may not be seen.
    /// `private_seen`: what is private there is seen (no: a glob of another
    /// module's shows what is public alone).
    void declared(const RustSpace& in, std::string_view name, RustNeed need, RustSees private_seen,
                  bool& conditional, RustFound& out);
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
    RustTrace* trace_;                          // of the innermost question being answered
    std::map<Key, std::optional<Answer>> open_; // nullopt: being answered
    int depth_ = 0;
    bool cut_ = false;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_QUERY_HPP
