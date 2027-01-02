// Which crate a Rust file is in, and which module of it, by the layout Cargo and rustc
// give files and by the `mod`s that declare them (RustLayout).
#include "paths.hpp"
#include "rust_uses.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

/// A file is where the one that names it is, and so on: past this many the place it lies
/// in is all that is read.
constexpr int max_depth = 128;

class Deeper {
public:
    explicit Deeper(int& depth) : depth_(depth) { ++depth_; }

    ~Deeper() { --depth_; }

    Deeper(const Deeper&) = delete;
    Deeper& operator=(const Deeper&) = delete;
    Deeper(Deeper&&) = delete;
    Deeper& operator=(Deeper&&) = delete;

private:
    int& depth_;
};

bool root_name(std::string_view base) {
    return base == "lib.rs" || base == "main.rs";
}

/// Appends the parts of `text` between each `separator`.
void split(std::string_view text, std::string_view separator, std::vector<std::string>& out) {
    while (!text.empty()) {
        const auto cut = text.find(separator);
        out.emplace_back(text.substr(0, cut));
        text = cut == std::string_view::npos ? std::string_view{}
                                             : text.substr(cut + separator.size());
    }
}

/// `here` is the module at `target` or one inside it, `target` a path of the crates
/// of `there`. Two modules no crate is known for are placed against each other only
/// within one file (`same_file`), where their paths are the file's.
RustSees under_module(const RustModule& here, const RustModule& there, bool same_file,
                      std::span<const std::string> target) {
    if (here.roots.empty() || there.roots.empty()) {
        if (!here.roots.empty() || !there.roots.empty() || !same_file) {
            return RustSees::maybe;
        }
    } else {
        const auto theirs = [&](FileId root) {
            return std::ranges::find(there.roots, root) != there.roots.end();
        };
        if (std::ranges::none_of(here.roots, theirs)) {
            return RustSees::no; // another crate's module
        }
        if (!std::ranges::all_of(here.roots, theirs)) {
            return RustSees::maybe; // in one crate it is, in another it is not
        }
    }
    const bool prefix = target.size() <= here.path.size() &&
                        std::ranges::equal(target, std::span(here.path).first(target.size()));
    return prefix ? RustSees::yes : RustSees::no;
}

std::string under(std::string_view dir, std::string_view name) {
    return dir.empty() ? std::string(name) : std::string(dir) + "/" + std::string(name);
}

/// Before the others. Not by `insert`, in which GCC 13 sees a null pointer that is not there.
void add_above(std::vector<std::string>& below, std::string_view folder) {
    below.emplace_back(folder);
    std::ranges::rotate(below, below.end() - 1);
}

void add_roots(std::vector<FileId>& to, const std::vector<FileId>& more) {
    for (const auto root : more) {
        if (std::ranges::find(to, root) == to.end()) {
            to.push_back(root);
        }
    }
}

/// `here` is inside the module `named` from `there` (`super`, `crate::a`).
RustSees restricted_to(const RustModule& here, const RustModule& there, bool same_file,
                       std::span<const std::string> named) {
    std::vector<std::string> target;
    bool above = false; // past the top of a file no crate root is known to declare
    if (named.front() == "self" || named.front() == "super") {
        target = there.path;
        for (const auto& segment : named) {
            if (segment == "super" && !target.empty()) {
                target.pop_back();
            } else if (segment == "super" && there.roots.empty()) {
                above = true;
            } else if (segment == "super" || (above && segment != "self")) {
                return RustSees::maybe; // above a crate root, or below what is not known
            } else if (segment != "self") {
                target.push_back(segment);
            }
        }
    } else if (there.roots.empty()) {
        return RustSees::maybe; // `crate::a`, and which crate is not known
    } else {
        // `crate::a::b`; a path from the root of the crate in 2015 (`a::b`) too.
        target.assign(named.begin() + (named.front() == "crate" ? 1 : 0), named.end());
    }
    if (above) { // above the top of `in`'s file: all of it, and no more is known
        return here.roots.empty() && there.roots.empty() && same_file ? RustSees::yes
                                                                      : RustSees::maybe;
    }
    return under_module(here, there, same_file, target);
}

/// What `sees` says of every module of the one who asks, each of them asked of all the
/// modules the item is in: yes where one of those shows it. Maybe where they differ.
template <class Sees>
RustSees of_all(const std::vector<RustModule>& here, const std::vector<RustModule>& there,
                const Sees& sees) {
    std::optional<RustSees> all;
    for (const auto& from : here) {
        auto one = RustSees::no;
        for (const auto& in : there) {
            const auto shown = sees(from, in);
            one = one == RustSees::yes || shown == RustSees::no ? one : shown;
        }
        all = !all || *all == one ? one : RustSees::maybe;
    }
    return all.value_or(RustSees::maybe);
}

} // namespace

std::vector<FileId> RustLayout::roots_in(std::string_view dir, bool& asked) {
    std::vector<FileId> out;
    for (const std::string_view root : {"lib.rs", "main.rs"}) {
        if (const auto id = files_.find(under(dir, root)); id && !owned(*id, asked)) {
            out.push_back(*id);
        }
    }
    return out;
}

bool RustLayout::owned(FileId file, bool& asked) {
    auto known = owned_.find(file);
    if (known == owned_.end()) {
        const auto path = files_.path(file);
        std::vector<std::string> below{
            std::string(paths::without_extension(paths::basename(path)))};
        Owned found;
        // The nearest directory above with a root of its own: a crate whose modules may
        // reach this file. src/bin/x/main.rs and the like are crates whatever is above.
        for (auto dir = paths::dirname(path); !dir.empty();) {
            const auto folder = paths::basename(dir);
            if (folder == "bin" || folder == "tests" || folder == "examples" ||
                folder == "benches") {
                break;
            }
            add_above(below, folder);
            dir = paths::dirname(dir);
            const auto roots = roots_in(dir, found.asked);
            if (!roots.empty()) {
                found.asked = true;
                found.is =
                    std::ranges::any_of(roots, [&](FileId root) { return declares_(root, below); });
                break;
            }
        }
        known = owned_.emplace(file, found).first;
    }
    asked = asked || known->second.asked;
    return known->second.is;
}

std::optional<RustCrate> RustLayout::targets_of(FileId file) {
    const auto path = files_.path(file);
    std::vector<std::string> below; // the module it would be, from `dir` down
    if (paths::basename(path) != "mod.rs") {
        below.emplace_back(paths::without_extension(paths::basename(path)));
    }
    std::optional<RustCrate> nearest;
    for (auto dir = paths::dirname(path);; dir = paths::dirname(dir)) {
        const auto roots = cargo_.roots_in(dir);
        const bool declared =
            std::ranges::any_of(roots, [&](FileId root) { return declares_(root, below); });
        if (!roots.empty() && (declared || !nearest)) {
            nearest = RustCrate{std::string(dir), {roots.begin(), roots.end()}};
        }
        if (declared || dir.empty()) {
            return nearest;
        }
        add_above(below, paths::basename(dir));
    }
}

/// The crate roots `file` can belong to: as its package's manifest has them, else, with
/// none to read, as cargo would discover them.
std::optional<RustCrate> RustLayout::crate_of(FileId file, bool& asked) {
    const auto path = files_.path(file);
    auto dir = paths::dirname(path);
    if (cargo_.is_root(file)) {
        return RustCrate{std::string(dir), {file}};
    }
    if (cargo_.packaged(path)) {
        return targets_of(file);
    }
    if (root_name(paths::basename(path)) && !owned(file, asked)) {
        return RustCrate{std::string(dir), {file}};
    }
    const auto folder = paths::basename(dir);
    const auto is_module = [&] {
        return files_.contains(std::string(dir) + ".rs") || files_.contains(under(dir, "mod.rs"));
    };
    if (folder == "bin" && !is_module() && !roots_in(paths::dirname(dir), asked).empty()) {
        return RustCrate{std::string(dir), {file}}; // src/bin/tool.rs is a program
    }
    for (auto up = dir;; up = paths::dirname(up)) {
        if (auto roots = roots_in(up, asked); !roots.empty()) {
            return RustCrate{std::string(up), std::move(roots)};
        }
        if (up.empty()) {
            break;
        }
    }
    if ((folder == "tests" || folder == "examples" || folder == "benches") && !is_module()) {
        return RustCrate{std::string(dir), {file}}; // each one a crate, as Cargo has it
    }
    return std::nullopt;
}

RustLayout::Place RustLayout::lies(FileId file) {
    const auto path = files_.path(file);
    bool asked = false;
    Place out;
    out.crate = crate_of(file, asked);
    out.asks_roots = asked;
    out.root = out.crate && std::ranges::find(out.crate->roots, file) != out.crate->roots.end();
    out.dir = out.root || paths::basename(path) == "mod.rs" ? paths::dirname(path)
                                                            : paths::without_extension(path);
    return out;
}

const RustLayout::Place& RustLayout::place(FileId file) {
    if (const auto known = places_.find(file); known != places_.end()) {
        return known->second;
    }
    const auto by = elsewhere_(file);
    if (by.empty() || cargo_.is_root(file) || depth_ == max_depth) {
        return places_.emplace(file, lies(file)).first->second;
    }
    const Deeper deeper(depth_);
    places_.emplace(file, Place{}); // two files that name each other end here
    auto out = lies(file);
    out.by_path = by.front().by_path;
    if (out.root || laid_out(out).roots.empty()) {
        // A `#[path]` makes its file the owner of its directory, as mod.rs is.
        const auto path = files_.path(file);
        out = {.crate = {},
               .root = false,
               .asks_roots = out.asks_roots,
               .dir = std::string(out.by_path || paths::basename(path) == "mod.rs"
                                      ? paths::dirname(path)
                                      : paths::without_extension(path)),
               .moved = true,
               .by_path = out.by_path};
    }
    for (const auto& declared : by) {
        const auto above = place(declared.in.file); // a copy: more places come
        out.asks_roots = out.asks_roots || above.asks_roots;
        if (!above.crate) {
            continue;
        }
        if (!out.crate) {
            out.crate = above.crate;
        } else {
            add_roots(out.crate->roots, above.crate->roots);
        }
    }
    return places_[file] = std::move(out);
}

std::string RustLayout::module_dir(const RustSpace& space) {
    auto dir = place(space.file).dir;
    for (std::string_view inner = space.inner; !inner.empty();) {
        const auto cut = inner.find("::");
        dir = under(dir, inner.substr(0, cut));
        inner = cut == std::string_view::npos ? std::string_view{} : inner.substr(cut + 2);
    }
    return dir;
}

std::optional<FileId> RustLayout::child_in(std::string dir, std::string_view inner,
                                           std::string_view name) const {
    std::vector<std::string> modules;
    split(inner, "::", modules);
    for (const auto& module : modules) {
        dir = under(dir, module);
    }
    const auto base = under(dir, rust_unescaped(name));
    const auto beside = files_.find(base + ".rs");
    return beside ? beside : files_.find(base + "/mod.rs");
}

std::optional<FileId> RustLayout::child(const RustSpace& space, std::string_view name) {
    return child_in(place(space.file).dir, space.inner, name);
}

std::optional<FileId> RustLayout::child_beside(const RustSpace& space, std::string_view name) {
    if (!place(space.file).by_path) {
        return std::nullopt;
    }
    return child_in(std::string(paths::dirname(files_.path(space.file))), space.inner, name);
}

RustSees RustLayout::inside(const RustSpace& inner, const RustSpace& outer) {
    return of_all(modules_of(inner), modules_of(outer),
                  [&](const RustModule& here, const RustModule& there) {
                      return under_module(here, there, inner.file == outer.file, there.path);
                  });
}

RustModule RustLayout::laid_out(const Place& at) {
    // The file's path below the crate's directory is its module's path, in the crates
    // whose roots declare it `mod` by `mod`.
    RustModule out;
    const auto& top = at.crate ? at.crate->dir : at.dir;
    std::string_view below = at.dir;
    if (!at.crate || !(top.empty() || below.starts_with(top + "/"))) {
        return out;
    }
    below.remove_prefix(top.empty() ? 0 : top.size() + 1);
    split(below, "/", out.path);
    for (const auto root : at.crate->roots) {
        if (declares_(root, out.path)) {
            out.roots.push_back(root);
        }
    }
    return out;
}

std::vector<RustModule> RustLayout::modules_of(const RustSpace& space) {
    constexpr std::size_t max_modules = 8; // files named by files named twice, and so on
    auto known = modules_.find(space.file);
    if (known == modules_.end()) {
        std::vector<RustModule> own;
        const auto& at = place(space.file);
        const auto add = [&](RustModule module) {
            if (module.roots.empty()) {
                return;
            }
            const auto same = std::ranges::find(own, module.path, &RustModule::path);
            if (same == own.end()) {
                own.push_back(std::move(module));
            } else {
                add_roots(same->roots, module.roots);
            }
        };
        if (at.root) {
            add({.roots = {space.file}, .path = {}});
        } else {
            if (!at.moved) {
                add(laid_out(at));
            }
            modules_.emplace(space.file, own); // two files that name each other end here
            const Deeper deeper(depth_);
            for (const auto& declared : elsewhere_(space.file)) {
                if (depth_ > max_depth) {
                    break;
                }
                for (auto& above : modules_of(declared.in)) {
                    above.path.push_back(declared.name);
                    add(std::move(above));
                }
            }
        }
        if (own.size() > max_modules) {
            own.clear();
        }
        known = modules_.insert_or_assign(space.file, std::move(own)).first;
    }
    auto out = known->second;
    if (out.empty()) {
        out.emplace_back();
    }
    for (auto& module : out) {
        split(space.inner, "::", module.path);
    }
    return out;
}

std::vector<FileId> RustLayout::roots_of(FileId file) {
    std::vector<FileId> out;
    for (const auto& module : modules_of({file, {}})) {
        add_roots(out, module.roots);
    }
    return out;
}

std::uint16_t RustLayout::edition(FileId file) {
    return cargo_.edition(files_.path(file), roots_of(file));
}

RustSees RustLayout::same_crate(FileId a, FileId b) {
    if (a == b) {
        return RustSees::yes;
    }
    const auto here = roots_of(a);
    const auto there = roots_of(b);
    const auto shared = [](const std::vector<FileId>& x, const std::vector<FileId>& y) {
        return std::ranges::any_of(
            x, [&](FileId root) { return std::ranges::find(y, root) != y.end(); });
    };
    if (!here.empty() && !there.empty()) {
        return shared(here, there) ? RustSees::yes : RustSees::no;
    }
    // A module nobody declares is of one of the crates it may be of, or of none.
    const auto possible = [&](FileId file, const std::vector<FileId>& roots) {
        const auto& around = crate(file);
        return !roots.empty() || !around ? roots : around->roots;
    };
    const auto one = possible(a, here);
    const auto other = possible(b, there);
    return one.empty() || other.empty() || shared(one, other) ? RustSees::maybe : RustSees::no;
}

RustSees RustLayout::sees(const RustSpace& from, const RustSpace& in,
                          std::string_view restriction) {
    if (restriction == "crate") {
        return same_crate(from.file, in.file) == RustSees::no ? RustSees::no : RustSees::yes;
    }
    std::vector<std::string> named;
    split(restriction, "::", named);
    if (named.empty()) {
        return RustSees::maybe;
    }
    return of_all(modules_of(from), modules_of(in),
                  [&](const RustModule& here, const RustModule& there) {
                      return restricted_to(here, there, from.file == in.file, named);
                  });
}

} // namespace ulsp::analysis::resolve
