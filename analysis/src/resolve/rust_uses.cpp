#include "rust_uses.hpp"

#include "paths.hpp"

#include <algorithm>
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

bool RustLayout::inside(const RustSpace& inner, const RustSpace& outer) {
    if (inner.file == outer.file) {
        return outer.inner.empty() || inner.inner == outer.inner ||
               inner.inner.starts_with(outer.inner + "::");
    }
    if (is_root(inner.file)) {
        return false; // a root is in no other file's module
    }
    const auto dir = module_dir(outer);
    return dir.empty() || module_dir(inner).starts_with(dir + "/");
}

int RustLayout::distance(const RustSpace& inner, const RustSpace& outer) {
    if (inside(inner, outer)) {
        return 0;
    }
    const auto& crate = this->crate(outer.file);
    const auto& theirs = this->crate(inner.file);
    if (!crate || !theirs || crate->dir != theirs->dir) {
        return kFar;
    }
    const auto there = module_dir(inner);
    auto dir = module_dir(outer);
    for (int up = 1; dir != crate->dir && !dir.empty(); ++up) {
        dir = std::string(paths::dirname(dir));
        if (dir == crate->dir || there == dir || there.starts_with(dir + "/")) {
            return up;
        }
    }
    return kFar;
}

int RustLayout::reach(const RustSpace& space, std::string_view restriction) {
    std::vector<std::string_view> path;
    for (auto rest = restriction; !rest.empty();) {
        const auto cut = rest.find("::");
        path.push_back(rest.substr(0, cut));
        rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 2);
    }
    if (path.empty()) {
        return 0;
    }
    if (path.front() == "self" || path.front() == "super") {
        int up = 0;
        for (const auto segment : path) {
            if (segment == "super") {
                ++up;
            } else if (segment != "self") {
                return 0; // `super::a`: no module above this one
            }
        }
        return up;
    }
    // `crate::a::b`; a path from the root of the crate in 2015 (`a::b`) too.
    const auto& crate = this->crate(space.file);
    if (!crate) {
        return 0;
    }
    const auto from_root = static_cast<int>(path.size()) - (path.front() == "crate" ? 1 : 0);
    const auto dir = module_dir(space);
    int depth = 0;
    if (dir != crate->dir) {
        const auto below =
            std::string_view(dir).substr(crate->dir.empty() ? 0 : crate->dir.size() + 1);
        depth = 1 + static_cast<int>(std::ranges::count(below, '/'));
    }
    return std::max(depth - from_root, 0);
}

} // namespace ulsp::analysis::resolve
