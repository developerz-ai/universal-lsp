// Swift modules: `import Geometry` names a module, never a file, and a
// module's files see each other without importing. Nothing in a source file
// says which module it is in. Its package's manifest does where it gives a
// target a `path:`, an `exclude:` or its `sources:`, and SwiftPM's default layout: a target is
// `<package>/Sources/<Target>/` or `<package>/Tests/<Target>/`, whole tree,
// and a package inside another has a Package.swift of its own.
// Any other layout (an Xcode project) has no module here and keeps
// workspace-wide names.
#include "imports.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "paths.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::string_view manifest = "Package.swift";

/// `fn(target directory)` for each `Sources/<Target>/` or `Tests/<Target>/`
/// in `path` that starts at or after `from`, outermost first.
template <class Fn>
void each_target(std::string_view path, std::size_t from, Fn&& fn) {
    for (auto begin = from;;) {
        const auto slash = path.find('/', begin);
        if (slash == std::string_view::npos) {
            return;
        }
        const auto dir = path.substr(begin, slash - begin);
        const auto end = path.find('/', slash + 1);
        if ((dir == "Sources" || dir == "Tests") && end != std::string_view::npos &&
            !fn(path.substr(0, end))) {
            return;
        }
        begin = slash + 1;
    }
}

/// The paths in `["a.swift", "b/"]`, those of both lists in `x ? ["a"] : ["b"]`; none where it is
/// anything else, which the manifest works out as it runs.
std::optional<std::vector<std::string>> strings_of(std::string_view text) {
    std::vector<std::string> out;
    bool name = false; // of a condition, if a `?` is next
    for (std::size_t at = 0; at < text.size(); ++at) {
        const char c = text[at];
        const auto rest = text.substr(at);
        if (c == '"') {
            const auto end = text.find('"', at + 1);
            const auto file = text.substr(at + 1, end - at - 1);
            if (name || end == std::string_view::npos ||
                file.find('\\') != std::string_view::npos) {
                return std::nullopt;
            }
            if (auto path = paths::join({}, file)) { // else it is outside
                out.push_back(*std::move(path));
            }
            at = end;
        } else if (rest.starts_with("//") || rest.starts_with("/*")) {
            const auto end = text.find(rest[1] == '/' ? "\n" : "*/", at + 2);
            at = end == std::string_view::npos ? text.size() : end + (rest[1] == '/' ? 0 : 1);
        } else if (c == '?') {
            name = false;
        } else if (std::string_view("[],: \t\r\n").find(c) == std::string_view::npos) {
            name = true;
        }
    }
    return name ? std::nullopt : std::optional(std::move(out));
}

/// `sources: nil` is as good as not written: SwiftPM finds the files.
bool no_list(std::string_view text) {
    constexpr std::string_view blank = " \t\r\n";
    const auto from = std::min(text.find_first_not_of(blank), text.size());
    return text.substr(from, text.find_last_not_of(blank) + 1 - from) == "nil";
}

/// The nearest directory around `path` with a manifest.
std::optional<std::string_view> manifest_dir(std::string_view path, const FileSet& files) {
    auto dir = paths::dirname(path);
    while (!files.swift_package(dir)) {
        if (dir.empty()) {
            return std::nullopt;
        }
        dir = paths::dirname(dir);
    }
    return dir;
}

} // namespace

bool is_swift_manifest(std::string_view path) {
    return paths::basename(path) == manifest;
}

std::vector<std::string_view> swift_target_names(std::string_view path) {
    std::vector<std::string_view> names;
    if (path.ends_with(".swift")) {
        each_target(path, 0, [&](std::string_view root) {
            const auto name = paths::basename(root);
            if (std::ranges::find(names, name) == names.end()) {
                names.push_back(name);
            }
            return true;
        });
    }
    return names;
}

std::vector<std::string_view> swift_modules(std::string_view path, const FileSet& files) {
    auto names = swift_target_names(path);
    for (const auto* target : files.declared(path)) {
        if (std::ranges::find(names, target->name) == names.end()) {
            names.emplace_back(target->name);
        }
    }
    return names;
}

std::vector<SwiftTarget> swift_declared_targets(const extract::FileFacts& facts,
                                                std::string_view path) {
    std::vector<SwiftTarget> out;
    const auto& given = *facts.namespace_aliases;
    // A row for each argument that says something, the text of a list with its label.
    constexpr std::string_view excluded = "exclude:";
    constexpr std::string_view alone = "sources:";
    for (std::size_t i = 0; i < given.size(); ++i) {
        const auto text = facts.str(given.target[i]);
        if (text.starts_with(excluded) || text.starts_with(alone)) {
            continue;
        }
        if (auto dir = paths::join(paths::dirname(path), text)) {
            out.push_back({.name = std::string(facts.str(given.name[i])),
                           .dir = std::move(*dir),
                           .placed = true,
                           .without = {},
                           .only = {}});
        }
    }
    for (std::size_t i = 0; i < given.size(); ++i) {
        const auto text = facts.str(given.target[i]);
        const bool taken_out = text.starts_with(excluded);
        if (!taken_out && (!text.starts_with(alone) || no_list(text.substr(alone.size())))) {
            continue;
        }
        // Not told which: any may be taken out, and none is alone.
        const auto files =
            strings_of(text.substr(taken_out ? excluded.size() : alone.size()))
                .value_or(taken_out ? std::vector<std::string>{""} : std::vector<std::string>{});
        // Of two targets of the name, by an `#if`, which one this is said of is not told.
        const auto name = facts.str(given.name[i]);
        if (std::ranges::find(out, name, &SwiftTarget::name) == out.end()) {
            out.push_back(
                {.name = std::string(name), .dir = {}, .placed = false, .without = {}, .only = {}});
        }
        for (auto& target : out) {
            if (target.name != name) {
                continue;
            }
            if (taken_out) {
                target.without.insert(target.without.end(), files.begin(), files.end());
            } else {
                target.only = files;
            }
        }
    }
    return out;
}

// The outermost target of the innermost package that a manifest shows:
// `Sources/App/Tests/` is a folder of App unless `Sources/App` is a package.
SwiftHome swift_home_of(std::string_view path, const FileSet& files) {
    SwiftHome home;
    const auto package = manifest_dir(path, files);
    home.package = package;
    if (const auto targets = files.declared(path); !targets.empty()) {
        const auto& target = *targets.front();
        home.root = target.dir.empty() ? "." : target.dir;
        home.name = target.name;
        for (const auto* each : targets) {
            home.names.push_back(each->name);
        }
        return home;
    }
    std::string_view root;
    if (path.ends_with(".swift")) {
        const auto from = package.value_or(std::string_view{});
        each_target(path, from.empty() ? 0 : from.size() + 1, [&](std::string_view found) {
            root = found;
            return false;
        });
    }
    if (!root.empty() && !files.left_out(path, root)) {
        home.root = root;
        home.name = paths::basename(root);
        home.names = {home.name};
        home.package = paths::dirname(paths::dirname(root));
    }
    return home;
}

namespace detail {

ImportResolution resolve_swift(const ImportRequest& r, FileSet& files) {
    ImportResolution out;
    // `import struct Geometry.Circle`: the module leads, and the import shows
    // that one declaration.
    const auto dot = r.spec.find('.');
    const auto module = r.spec.substr(0, dot);
    out.implicit_binding = module;
    if (dot != std::string_view::npos) {
        out.original = r.spec.substr(r.spec.rfind('.') + 1);
    }
    const auto own = swift_home_of(r.importer, files);
    std::vector<std::pair<std::string_view, FileId>> in_targets;
    std::vector<std::string_view> roots;
    std::vector<std::string_view> in_package;
    for (const auto file : files.in_module(module)) {
        const auto& there = files.swift_home(file);
        if (there.same_target(own) || std::ranges::find(there.names, module) == there.names.end()) {
            continue;
        }
        const std::string_view root = there.root;
        if (own.package && there.package == own.package) {
            in_package.push_back(root);
        }
        in_targets.emplace_back(root, file);
        if (std::ranges::find(roots, root) == roots.end()) {
            roots.push_back(root);
        }
    }
    // The importer's own package first. Elsewhere only a name one package
    // has: which of two a manifest depends on is not known here.
    std::string_view target;
    if (!in_package.empty()) {
        target = in_package.front();
    } else if (roots.size() == 1) {
        target = roots.front();
    }
    for (const auto& [root, file] : in_targets) {
        if (root == target) {
            out.targets.push_back(file);
        }
    }
    std::ranges::sort(out.targets);
    out.external = out.targets.empty();
    return out;
}

std::vector<SymRef> swift_likely_bases(Workspace& ws, FileId file, BaseRow row,
                                       FlatSet<Sid>& consulted) {
    const auto& own = ws.records[file];
    const auto base = own.base(row);
    if (own.language != "swift" || ws.files.swift_home(file).in_target() ||
        !base.receiver.empty()) {
        return {};
    }
    const auto name = ws.strings.intern(base.name);
    consulted.insert(name);
    const auto entries = ws.names.by_name(name);
    std::vector<SymRef> out;
    for (std::size_t i = 0; i < entries.size() && entries.size() <= kCandidateCap; ++i) {
        const auto& e = entries[i];
        const auto& there = ws.records[e.ref.file];
        ws.candidates_examined.step();
        if (there.language == "swift" && extract::owns_members(e.kind) && !ws.file_local(e) &&
            there.surface().defs.visibility[e.ref.def] != extract::Visibility::private_ &&
            there.def_qname[e.ref.def] == name) {
            out.push_back(e.ref);
        }
    }
    return out;
}

} // namespace detail

// Another target sees what is `public` there, what is `package` when it is in
// the same package, or everything after `@testable import`. Nothing sees
// another file's `private`.
Lookup::Reach Lookup::swift_sees(SymRef ref) const {
    if (ref.file == file_ || ref.def == extract::kNone) {
        return Reach::yes;
    }
    const auto& defs = rec(ref.file).surface().defs;
    if (defs.visibility[ref.def] == extract::Visibility::private_) {
        return Reach::no;
    }
    const auto& own = ws_.files.swift_home(file_);
    const auto& there = ws_.files.swift_home(ref.file);
    if (own.same_target(there) || !own.in_target() || !there.in_target()) {
        return Reach::yes;
    }
    for (std::size_t i = 0; i < self_.imports.size(); ++i) {
        // The query names a `@testable import`, which needs no name, after its module.
        if (self_.surface().imports.bound_count[i] != 0 &&
            std::ranges::binary_search(self_.imports[i].targets, ref.file)) {
            return Reach::yes;
        }
    }
    for (auto def = ref.def; def != extract::kNone; def = defs.parent[def]) {
        const auto parent = defs.parent[def];
        const auto visibility = defs.visibility[def];
        if (visibility == extract::Visibility::public_) {
            continue;
        }
        if (visibility == extract::Visibility::package) {
            if (own.package != there.package) {
                return Reach::no;
            }
            continue;
        }
        // A protocol's requirements and an enum's cases are as visible as it is.
        if (visibility == extract::Visibility::unspecified && parent != extract::kNone &&
            (defs.kind[parent] == extract::DefKind::interface ||
             defs.kind[def] == extract::DefKind::enum_member)) {
            continue;
        }
        // `public extension` gives its members its own level: the facts do not say.
        const bool in_extension =
            parent == extract::kNone && rec(ref.file).def_qname[def] != rec(ref.file).def_name[def];
        return visibility == extract::Visibility::unspecified && in_extension ? Reach::maybe
                                                                              : Reach::no;
    }
    return Reach::yes;
}

void Lookup::limit_to_seen(Outcome& o) const {
    if (std::erase_if(o.targets, [&](SymRef ref) { return swift_sees(ref) == Reach::no; }) != 0) {
        o.count = static_cast<std::uint32_t>(o.targets.size());
        if (o.targets.empty()) {
            o.kind = Outcome::Kind::parked;
        }
    }
    const auto& own = ws_.files.swift_home(file_);
    o.demote_if([&](SymRef t) {
        return swift_sees(t) == Reach::maybe || ws_.files.swift_home(t.file).package != own.package;
    });
}

bool Lookup::swift_imports(SymRef ref) const {
    if (swift_sees(ref) == Reach::no) {
        return false;
    }
    const auto& facts = rec(ref.file).surface();
    const auto name = facts.str(facts.defs.qualified_name[ref.def]);
    const auto top = name.substr(0, name.find('.'));
    return std::ranges::any_of(self_.imports, [&](const ImportResolution& imp) {
        return (imp.original.empty() || imp.original == top) &&
               std::ranges::binary_search(imp.targets, ref.file);
    });
}

bool Lookup::prefer_swift_module(std::vector<SymRef>& refs) const {
    const auto& own = ws_.files.swift_home(file_);
    const auto in_own = [&](SymRef ref) {
        return ref.file == file_ ||
               (own.in_target() && ws_.files.swift_home(ref.file).same_target(own));
    };
    const auto in_imported = [&](SymRef ref) { return swift_imports(ref); };
    if (std::ranges::any_of(refs, in_own)) {
        std::erase_if(refs, [&](SymRef ref) { return !in_own(ref); });
        return true;
    }
    if (std::ranges::any_of(refs, in_imported)) {
        std::erase_if(refs, [&](SymRef ref) { return !in_imported(ref); });
        return true;
    }
    return !own.in_target(); // no module here: names are the workspace's
}

Outcome Lookup::swift_module(Sid name, extract::RefContext context) {
    const auto entries = ws_.names.by_name(name);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        return {}; // global() reports it over the cap; bounded work either way
    }
    const auto& own = ws_.files.swift_home(file_);
    std::vector<SymRef> found;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family != self_.family || !reachable(e) ||
            is_member(rec(e.ref.file).surface(), e.ref.def) || !accepts(context, e.kind)) {
            continue;
        }
        const auto& target = rec(e.ref.file);
        const auto& defs = target.surface().defs;
        // Top level only: `extension Circle { struct Box }` declares Circle.Box.
        if (defs.parent[e.ref.def] != extract::kNone || target.def_qname[e.ref.def] != name ||
            swift_sees(e.ref) == Reach::no) {
            continue;
        }
        const bool visible =
            (own.in_target() && ws_.files.swift_home(e.ref.file).same_target(own)) ||
            swift_imports(e.ref);
        if (visible) {
            found.push_back(e.ref);
        }
    }
    Overloads(*this).prefer_taking(found);
    // A module's own declaration shadows an imported one of the same name.
    prefer_swift_module(found);
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
