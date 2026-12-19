#include "rust_uses.hpp"

#include "paths.hpp"

#include <algorithm>
#include <span>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;

bool name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '#' || static_cast<unsigned char>(c) >= 0x80U; // `r#type`
}

/// Reads a use tree token by token; white space and comments are between tokens.
class UseReader {
public:
    UseReader(std::string_view text, std::vector<RustUse>& out) : text_(text), out_(out) {
        advance();
    }

    void tree(std::vector<std::string> path, int depth) {
        constexpr int max_depth = 32; // nobody nests braces like this
        if (depth > max_depth) {
            token_ = {}; // the rest binds nothing
            return;
        }
        const bool nested = !path.empty();
        if (token_ == "::" && !nested) {
            path.emplace_back(); // `::a`: from the crates, or the root of this one
        }
        take("::");
        bool itself = false;
        while (!token_.empty() && name_char(token_.front())) {
            itself = token_ == "self" && nested;
            if (!itself) {
                path.emplace_back(token_);
            }
            advance();
            if (!take("::")) {
                named(std::move(path));
                return;
            }
        }
        if (take("*")) {
            out_.push_back({.path = std::move(path), .bound = {}, .glob = true, .space = {}});
            return;
        }
        if (take("{")) {
            while (!token_.empty() && token_ != "}") {
                const auto* const before = token_.data();
                tree(path, depth + 1);
                take(",");
                if (token_.data() == before) {
                    token_ = {}; // text that is no use tree
                }
            }
            take("}");
        }
    }

private:
    void named(std::vector<std::string> path) {
        auto bound = path.empty() ? std::string{} : path.back();
        if (take("as")) {
            bound = token_ == "_" ? std::string_view{} : token_;
            advance();
        }
        if (!path.empty()) {
            out_.push_back(
                {.path = std::move(path), .bound = std::move(bound), .glob = false, .space = {}});
        }
    }

    bool take(std::string_view token) {
        if (token_ != token) {
            return false;
        }
        advance();
        return true;
    }

    void advance() {
        skip_trivia();
        std::size_t length = at_ < text_.size() ? 1 : 0;
        if (text_.substr(at_, 2) == "::") {
            length = 2;
        } else if (length != 0 && name_char(text_[at_])) {
            while (at_ + length < text_.size() && name_char(text_[at_ + length])) {
                ++length;
            }
        }
        token_ = text_.substr(at_, length);
        at_ += length;
    }

    void skip_trivia() {
        while (at_ < text_.size()) {
            if (text_.substr(at_, 2) == "//") {
                at_ = std::min(text_.find('\n', at_), text_.size());
            } else if (text_.substr(at_, 2) == "/*") {
                int open = 0; // they nest
                do {
                    const auto two = text_.substr(at_, 2);
                    open += two == "/*" ? 1 : two == "*/" ? -1 : 0;
                    at_ += two == "/*" || two == "*/" ? 2U : 1U;
                } while (open > 0 && at_ < text_.size());
            } else if (std::string_view(" \t\r\n").find(text_[at_]) != std::string_view::npos) {
                ++at_;
            } else {
                return;
            }
        }
    }

    std::string_view text_;
    std::vector<RustUse>& out_;
    std::size_t at_ = 0;
    std::string_view token_;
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

} // namespace

std::vector<RustUse> read_rust_use(std::string_view tree) {
    std::vector<RustUse> out;
    UseReader(tree, out).tree({}, 0);
    return out;
}

RustUses::RustUses(StringPool& strings, const extract::FileFacts& facts) {
    const auto& imports = facts.imports;
    const auto& defs = facts.defs;
    // Both tables are in document order, and a module's range holds its items.
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    for (std::uint32_t row = 0; row < imports.size(); ++row) {
        const auto at = imports.range[row].bytes.begin;
        for (; next < defs.size() && defs.range[next].bytes.begin <= at; ++next) {
            if (defs.kind[next] == DefKind::module) {
                open.push_back(next);
            }
        }
        while (!open.empty() && defs.range[open.back()].bytes.end <= at) {
            open.pop_back();
        }
        const auto seen = imports.visible[row];
        const auto module_end = open.empty() ? std::uint32_t{0} : defs.range[open.back()].bytes.end;
        for (auto& use : read_rust_use(facts.str(imports.spec[row]))) {
            use.row = row;
            use.space =
                open.empty() ? std::string_view{} : facts.str(defs.qualified_name[open.back()]);
            use.in_block = !seen.empty() && seen.end != module_end;
            use.reexport = imports.reexport[row] != 0;
            use.restriction = facts.str(imports.restriction[row]);
            restricted = restricted || !use.restriction.empty();
            use.conditional = imports.conditional[row] != 0;
            if (use.path.size() == 1 && !use.glob && imports.bound_count[row] == 1) {
                // `extern crate a as b;`: the name is no part of the spec.
                use.bound = facts.str(imports.bound_names[imports.first_bound[row]]);
            }
            const auto end = seen.empty() ? ScopedRows<Sid>::kOpen : seen.end;
            const auto index = static_cast<std::uint32_t>(all.size());
            if (use.glob) {
                globs.add(0, seen.begin, end, index);
            } else if (!use.bound.empty()) {
                named.add(strings.intern(use.bound), seen.begin, end, index);
            }
            all.push_back(std::move(use));
        }
    }
    named.index();
    globs.index();
}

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
            below.insert(below.begin(), std::string(folder));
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

/// The crate roots `file` can belong to.
std::optional<RustCrate> RustLayout::crate_of(FileId file, bool& asked) {
    const auto path = files_.path(file);
    auto dir = paths::dirname(path);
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

const RustLayout::Place& RustLayout::place(FileId file) {
    if (const auto known = places_.find(file); known != places_.end()) {
        return known->second;
    }
    const auto path = files_.path(file);
    bool asked = false;
    Place place{.crate = crate_of(file, asked), .root = false, .asks_roots = false, .dir = {}};
    place.asks_roots = asked;
    place.root =
        place.crate && std::ranges::find(place.crate->roots, file) != place.crate->roots.end();
    place.dir = place.root || paths::basename(path) == "mod.rs" ? paths::dirname(path)
                                                                : paths::without_extension(path);
    return places_.emplace(file, std::move(place)).first->second;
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

std::optional<FileId> RustLayout::child(const RustSpace& space, std::string_view name) {
    const auto base = under(module_dir(space), name);
    const auto beside = files_.find(base + ".rs");
    return beside ? beside : files_.find(base + "/mod.rs");
}

RustSees RustLayout::inside(const RustSpace& inner, const RustSpace& outer) {
    const auto there = module_of(outer);
    return under_module(module_of(inner), there, inner.file == outer.file, there.path);
}

RustModule RustLayout::module_of(const RustSpace& space) {
    auto known = modules_.find(space.file);
    if (known == modules_.end()) {
        RustModule own;
        const auto& at = place(space.file);
        if (at.root) {
            own.roots = {space.file};
        } else if (at.crate) {
            // The file's path below the crate's directory is its module's path, in
            // the crates whose roots declare it `mod` by `mod`.
            std::string_view below = at.dir;
            const auto& top = at.crate->dir;
            if (top.empty() || (below.starts_with(top + "/"))) {
                below.remove_prefix(top.empty() ? 0 : top.size() + 1);
                split(below, "/", own.path);
                for (const auto root : at.crate->roots) {
                    if (declares_(root, own.path)) {
                        own.roots.push_back(root);
                    }
                }
            }
            if (own.roots.empty()) {
                own.path.clear();
            }
        }
        known = modules_.emplace(space.file, std::move(own)).first;
    }
    RustModule out = known->second;
    split(space.inner, "::", out.path);
    return out;
}

RustSees RustLayout::sees(const RustSpace& from, const RustSpace& in,
                          std::string_view restriction) {
    const auto there = module_of(in);
    const auto here = module_of(from);
    std::vector<std::string> named;
    split(restriction, "::", named);
    if (named.empty()) {
        return RustSees::maybe;
    }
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
        return here.roots.empty() && there.roots.empty() && from.file == in.file ? RustSees::yes
                                                                                 : RustSees::maybe;
    }
    return under_module(here, there, from.file == in.file, target);
}

} // namespace ulsp::analysis::resolve
