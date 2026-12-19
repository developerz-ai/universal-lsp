// Where a Rust module stands: the crate root a path starts at, and the module
// above one, by the `mod`s that declare each file (RustLayout::module_of).
#include "paths.hpp"
#include "records.hpp"
#include "rust_query.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::kNone;

SymRef RustPaths::Query::ref_of(const RustSpace& space) const {
    if (space.inner.empty()) {
        return {space.file, kNone};
    }
    const auto cut = space.inner.rfind("::");
    const auto row = paths_.module_row(
        {space.file, cut == std::string::npos ? std::string{} : space.inner.substr(0, cut)},
        std::string_view(space.inner).substr(cut == std::string::npos ? 0 : cut + 2));
    return {space.file, row.value_or(kNone)};
}

void RustPaths::Query::depend_on_place(FileId file) {
    const auto dir = paths_.layout_.module_dir({file, {}});
    for (std::string_view rest = dir; !rest.empty();) {
        const auto cut = rest.find('/');
        trace_->names.insert(ws_.strings.intern(rest.substr(0, cut)));
        rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 1);
    }
}

RustFound RustPaths::Query::root(const RustSpace& from) {
    RustFound out;
    const auto& crate = paths_.layout_.crate(from.file);
    if (!crate) {
        return out;
    }
    // The root whose `mod`s declare the file. lib.rs and main.rs are two crates: with
    // both declaring it, or none, every root is an answer in doubt.
    depend_on_place(from.file);
    const auto declaring = paths_.layout_.module_of({from.file, {}}).roots;
    out.doubt = declaring.size() != 1;
    for (const auto file : out.doubt ? crate->roots : declaring) {
        out.refs.push_back({file, kNone});
    }
    return out;
}

/// The modules at `dir` that declare `mod name`: of a file there, or inline in one
/// above. Every one there when none declares it.
std::vector<SymRef> RustPaths::Query::module_at(std::string_view dir,
                                                const std::optional<RustCrate>& crate,
                                                std::string_view name) {
    std::vector<SymRef> out;
    if (crate && dir == crate->dir) {
        for (const auto file : crate->roots) {
            out.push_back({file, kNone});
        }
    } else {
        for (const auto& file : {std::string(dir) + ".rs", std::string(dir) + "/mod.rs"}) {
            if (const auto id = ws_.files.find(file)) {
                out.push_back({*id, kNone});
                break;
            }
        }
        // `mod a { mod b; }`: src/a/b.rs is in a module that has no file, and a
        // src/a.rs beside it is a stray one.
        const auto base = paths::basename(dir);
        for (auto ref :
             dir.empty() ? std::vector<SymRef>{} : module_at(paths::dirname(dir), crate, base)) {
            ref = ref_of({ref.file, rust_joined(space_of(ref).inner, base)});
            if (ref.def != kNone && !rust_out_of_line(rec(ref.file), ref.def)) {
                out.push_back(ref); // `mod a;` there is the file found above
            }
        }
    }
    auto declaring = out;
    std::erase_if(declaring, [&](SymRef ref) { return !paths_.declares(space_of(ref), name); });
    return declaring.empty() ? out : declaring;
}

RustFound RustPaths::Query::parent(const RustSpace& space) {
    RustFound out;
    if (!space.inner.empty()) {
        const auto cut = space.inner.rfind("::");
        out.refs = {
            ref_of({space.file, cut == std::string::npos ? "" : space.inner.substr(0, cut)})};
        return out;
    }
    if (paths_.layout_.is_root(space.file)) {
        return out;
    }
    // The module that declares the file, `mod` by `mod` from each root that does.
    depend_on_place(space.file);
    const auto own = paths_.layout_.module_of(space);
    const auto above = std::span(own.path).first(own.path.empty() ? 0 : own.path.size() - 1);
    for (const auto root : own.roots) {
        for (const auto& module : paths_.modules_at({root, {}}, above)) {
            if (const auto ref = ref_of(module);
                std::ranges::find(out.refs, ref) == out.refs.end()) {
                out.refs.push_back(ref);
            }
        }
    }
    if (out.refs.empty()) {
        // No root declares it: the module its directory would be is a guess.
        const auto& crate = paths_.layout_.crate(space.file);
        const auto dir = paths_.layout_.module_dir(space);
        out.refs = module_at(paths::dirname(dir), crate, paths::basename(dir));
        out.doubt = true;
    }
    return out;
}

} // namespace ulsp::analysis::resolve
