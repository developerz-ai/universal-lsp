#include "rust_uses.hpp"

#include "paths.hpp"

#include <algorithm>
#include <array>
#include <iterator>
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
    using Places = std::vector<std::uint32_t>;

    UseReader(std::string_view text, std::vector<RustUse>& out, std::vector<Places>* places)
        : text_(text), out_(out), places_(places) {
        advance();
    }

    void tree(std::vector<std::string> path, Places at, int depth) {
        constexpr int max_depth = 32; // nobody nests braces like this
        if (depth > max_depth) {
            token_ = {}; // the rest binds nothing
            return;
        }
        const bool nested = !path.empty();
        if (token_ == "::" && !nested) {
            path.emplace_back(); // `::a`: from the crates, or the root of this one
            stands(at);
        }
        take("::");
        bool itself = false;
        while (!token_.empty() && name_char(token_.front())) {
            itself = token_ == "self" && nested;
            if (!itself) {
                path.emplace_back(token_);
                stands(at);
            }
            advance();
            if (!take("::")) {
                named(std::move(path), std::move(at));
                return;
            }
        }
        if (take("*")) {
            out_.push_back({.path = std::move(path), .bound = {}, .glob = true, .space = {}});
            tell(std::move(at));
            return;
        }
        if (take("{")) {
            while (!token_.empty() && token_ != "}") {
                const auto* const before = token_.data();
                tree(path, at, depth + 1);
                take(",");
                if (token_.data() == before) {
                    token_ = {}; // text that is no use tree
                }
            }
            take("}");
        }
    }

private:
    std::uint32_t begin() const { return static_cast<std::uint32_t>(at_ - token_.size()); }

    void stands(Places& at) const {
        if (places_ != nullptr) {
            at.push_back(begin());
        }
    }

    void tell(Places at) {
        if (places_ != nullptr) {
            places_->push_back(std::move(at));
        }
    }

    void named(std::vector<std::string> path, Places at) {
        auto bound = path.empty() ? std::string{} : path.back();
        auto bound_at = kNone;
        if (take("as")) {
            bound = token_ == "_" ? std::string_view{} : token_;
            bound_at = begin();
            advance();
        }
        if (!path.empty()) {
            out_.push_back({.path = std::move(path),
                            .bound = std::move(bound),
                            .bound_at = bound_at,
                            .glob = false,
                            .space = {}});
            tell(std::move(at));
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
    std::vector<Places>* places_;
    std::size_t at_ = 0;
    std::string_view token_;
};

} // namespace

std::string_view rust_unescaped(std::string_view name) noexcept {
    return name.substr(name.starts_with("r#") ? 2 : 0);
}

std::string rust_plain(std::string_view path) {
    std::string out;
    while (path.find("r#") != std::string_view::npos) {
        const auto end = path.find("::");
        out.append(rust_unescaped(path.substr(0, end)));
        out.append(end == std::string_view::npos ? "" : "::");
        path = end == std::string_view::npos ? std::string_view{} : path.substr(end + 2);
    }
    return out.append(path);
}

std::string rust_inner(const extract::FileFacts& facts, std::uint32_t def) {
    return def == kNone ? std::string{} : rust_plain(facts.str(facts.defs.qualified_name[def]));
}

std::vector<RustUse> read_rust_use(std::string_view tree,
                                   std::vector<std::vector<std::uint32_t>>* places) {
    std::vector<RustUse> out;
    UseReader(tree, out, places).tree({}, {}, 0);
    return out;
}

std::vector<RustUse> read_rust_import(const extract::FileFacts& facts, std::uint32_t row,
                                      std::vector<std::vector<std::uint32_t>>* places) {
    const auto& imports = facts.imports;
    auto out = read_rust_use(facts.str(imports.spec[row]), places);
    for (auto& use : out) {
        if (imports.project_wide[row] == 0) {
            continue;
        }
        use.bound = imports.bound_count[row] == 0
                        ? std::string{}
                        : std::string(facts.str(imports.bound_names[imports.first_bound[row]]));
        if (use.path != std::vector<std::string>{"self"}) {
            // Not by `insert`, in which GCC 13 sees a null pointer that is not there.
            use.path.emplace_back();
            std::ranges::rotate(use.path, std::prev(use.path.end()));
            if (places != nullptr) {
                places->front().push_back(0);
                std::ranges::rotate(places->front(), std::prev(places->front().end()));
            }
        } else {
            use.path.front() = "crate";
        }
    }
    return out;
}

bool rust_sysroot(std::string_view name) noexcept {
    static constexpr std::array crates{std::string_view{"alloc"}, std::string_view{"core"},
                                       std::string_view{"proc_macro"}, std::string_view{"std"},
                                       std::string_view{"test"}};
    return std::ranges::find(crates, name) != crates.end();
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
            use.space = rust_inner(facts, open.empty() ? kNone : open.back());
            use.in_block = !seen.empty() && seen.end != module_end;
            use.reexport = imports.reexport[row] != 0;
            use.restriction = rust_plain(facts.str(imports.restriction[row]));
            restricted = restricted || !use.restriction.empty();
            use.conditional = imports.conditional[row] != 0;
            use.given = imports.conditional[row] == extract::Imports::kGiven;
            use.of_crate = imports.project_wide[row] != 0;
            if (use.path.size() == 1 && !use.glob && imports.bound_count[row] == 1) {
                // `extern crate a as b;`: the name is no part of the spec.
                use.bound = facts.str(imports.bound_names[imports.first_bound[row]]);
            }
            const auto unescape = [](std::string& name) {
                name.erase(0, name.size() - rust_unescaped(name).size());
            };
            unescape(use.bound);
            std::ranges::for_each(use.path, unescape);
            const auto end = seen.empty() ? ScopedRows<Sid>::kOpen : seen.end;
            const auto index = static_cast<std::uint32_t>(all.size());
            if (use.glob) {
                globs.add(0, seen.begin, end, index);
                if (!use.in_block) {
                    item_globs[use.space].push_back(index);
                }
            } else if (!use.bound.empty()) {
                named.add(strings.intern(use.bound), seen.begin, end, index);
            }
            all.push_back(std::move(use));
        }
    }
    named.index();
    globs.index();
}

} // namespace ulsp::analysis::resolve
