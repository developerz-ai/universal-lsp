// Where a Rust module stands: the crate root a path starts at, and the module
// above one, by the `mod`s that declare each file (RustLayout::module_of).
#include "paths.hpp"
#include "records.hpp"
#include "rust_query.hpp"

#include <algorithm>
#include <array>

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
    // By every name of its path, and so by a `mod` or a `#[path]` that names it; where one
    // does from elsewhere, by those of the file that has it.
    std::vector<FileId> open{file};
    for (std::size_t i = 0; i < open.size(); ++i) {
        for (auto rest = paths::without_extension(ws_.files.path(open[i])); !rest.empty();) {
            const auto cut = rest.find('/');
            trace_->names.insert(ws_.strings.intern(rest.substr(0, cut)));
            rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 1);
        }
        for (const auto& declared : paths_.elsewhere(open[i])) {
            trace_->names.insert(ws_.strings.intern(declared.name));
            if (std::ranges::find(open, declared.in.file) == open.end()) {
                open.push_back(declared.in.file);
            }
        }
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
    const auto declaring = paths_.layout_.roots_of(from.file);
    out.doubt = declaring.size() != 1;
    for (const auto file : declaring.empty() ? crate->roots : declaring) {
        out.refs.push_back({file, kNone});
    }
    return out;
}

RustFound RustPaths::Query::by_manifest(const RustSpace& from, std::string_view name) {
    depend_on_place(from.file);
    const auto roots = paths_.layout_.roots_of(from.file);
    const auto crate = ws_.cargo.named(ws_.files.path(from.file), roots, name);
    RustFound out{.refs = {}, .external = crate.known && crate.roots.empty(), .doubt = crate.doubt};
    for (const auto root : crate.roots) {
        out.refs.push_back({root, kNone});
    }
    for (const auto& path : crate.awaited) { // it may appear later
        trace_->stems.insert(ws_.strings.intern(paths::stem(path)));
    }
    return out;
}

RustFound RustPaths::Query::extern_crate(const RustSpace& from, const RustUse& use) {
    if (use.path.front() != "self") {
        return by_manifest(from, use.path.front());
    }
    RustFound out; // `extern crate self as name;`
    for (const auto root : paths_.layout_.roots_of(from.file)) {
        out.refs.push_back({root, kNone});
    }
    return out;
}

RustFound RustPaths::Query::crate_named(const RustSpace& from, std::string_view name) {
    depend_on_place(from.file);
    // `extern crate a as b;` at the root of a crate names `b` in all of it, whatever the manifest
    // calls so.
    RustFound out;
    const auto roots = paths_.layout_.roots_of(from.file);
    bool everywhere = !roots.empty(); // in each crate and build of the file
    bool said = false;                // in some, also of a crate that is not here
    bool apart = false;               // and of another one in another crate or build
    for (const auto root : roots) {
        trace_->names.insert(ws_.strings.intern(rust_crates_of(ws_.files.path(root))));
        const auto& uses = paths_.uses(root); // read: a name that it alone binds has an id then
        bool stands = false;
        if (const auto wanted = ws_.strings.find(name)) {
            uses.named.around(*wanted, ScopedRows<Sid>::kOpen, [&](const auto& entry) {
                const auto& use = uses.all[entry.row];
                if (use.of_crate && use.space.empty() && !use.in_block) {
                    const auto one = extern_crate({root, {}}, use);
                    apart = apart || (said && one.refs != out.refs);
                    out.add(one);
                    said = true;
                    stands = stands || built(root, use) == RustHands::on;
                }
                return true;
            });
        }
        everywhere = everywhere && stands;
    }
    out.doubt = out.doubt || apart;
    if (everywhere) {
        return out;
    }
    const auto own = by_manifest(from, name);
    const bool either = said && own.refs != out.refs;
    out.add(own);
    out.doubt = out.doubt || either;
    return out;
}

bool RustPaths::Query::may_be_crate(const RustSpace& from, std::string_view name) {
    if (rust_sysroot(name) || !ws_.cargo.packaged(ws_.files.path(from.file))) {
        return true;
    }
    const auto crate = crate_named(from, name);
    return crate.external || !crate.refs.empty();
}

RustFound RustPaths::Query::or_crate(RustFound start, const RustSpace& from,
                                     std::string_view name) {
    if (start.absent && may_be_crate(from, name)) {
        start.add({.refs = crate_named(from, name).refs, .external = false, .doubt = true});
    }
    return start;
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
        if (!dir.empty()) { // either file has the directory's name (file_stems), and may come
            trace_->stems.insert(ws_.strings.intern(paths::basename(dir)));
        }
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
    depend_on_place(space.file);
    const auto add = [&](const RustSpace& module) {
        if (const auto ref = ref_of(module); std::ranges::find(out.refs, ref) == out.refs.end()) {
            out.refs.push_back(ref);
        }
    };
    for (const auto& declared : paths_.elsewhere(space.file)) {
        add(declared.in);
    }
    // The module that declares the file, `mod` by `mod` from each root that does.
    for (const auto& own : paths_.layout_.modules_of(space)) {
        const auto above = std::span(own.path).first(own.path.empty() ? 0 : own.path.size() - 1);
        for (const auto root : own.roots) {
            for (const auto& module : paths_.modules_at({root, {}}, above)) {
                add(module);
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
