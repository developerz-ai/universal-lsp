#include "msbuild.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() &&
           (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

void add_sdks(MsBuildDoc& doc, std::string_view list) {
    for (auto& s : msbuild_list(list)) {
        s.erase(std::min(s.find('/'), s.size()));
        doc.sdks.push_back(std::move(s));
    }
}

/// An item's metadata, written as an attribute or a child element (the last wins).
struct Metadata {
    bool present = false;
    bool known = true; // no condition on it, no reference in it
    std::string value;
};

Metadata metadata(const XmlElement& item, std::string_view name) {
    Metadata m;
    if (item.has_attr(name)) {
        m = {.present = true, .known = true, .value = std::string(trim(item.attr(name)))};
        m.known = msbuild_literal(m.value);
    }
    for (const auto& c : item.children) {
        if (same_name(c.name, name)) {
            m = {.present = true, .known = true, .value = std::string(trim(c.text))};
            // A conditional one may or may not replace the value before it.
            m.known = !c.has_attr("Condition") && msbuild_literal(m.value);
        }
    }
    return m;
}

/// The metadata that decides what a Using or ProjectReference item does: Alias and
/// Static (`global using A = N;`, `global using static N.C;`), ReferenceOutputAssembly
/// and Aliases (an assembly not referenced, or under an extern alias).
constexpr std::array<std::string_view, 2> kUsingShape = {"Alias", "Static"};
constexpr std::array<std::string_view, 2> kReferenceShape = {"ReferenceOutputAssembly", "Aliases"};

/// Whether `item` (a Using or a ProjectReference) does what is modelled: puts its
/// namespace in scope, references its project's assembly. no for an alias or a
/// reference that is no assembly reference; maybe when its metadata is not known.
Tri plain(const XmlElement& item, bool is_using) {
    if (is_using) {
        const auto alias = metadata(item, "Alias");
        if (alias.present && alias.known && !alias.value.empty()) {
            return Tri::no; // binds a name, brings no extension
        }
        return alias.present && !alias.known ? Tri::maybe : Tri::yes;
    }
    const auto out = metadata(item, "ReferenceOutputAssembly");
    if (out.present && out.known && same_name(out.value, "false")) {
        return Tri::no; // a build order, not a reference
    }
    const auto aliases = metadata(item, "Aliases");
    return (out.present && !out.known) ||
                   (aliases.present &&
                    !(aliases.known && (aliases.value.empty() || aliases.value == "global")))
               ? Tri::maybe
               : Tri::yes;
}

bool shapes(const XmlElement& item, bool is_using) {
    return std::ranges::any_of(is_using ? kUsingShape : kReferenceShape,
                               [&](std::string_view m) { return metadata(item, m).present; });
}

/// `global using static N.C;`, or perhaps: Static true, or not known.
bool may_be_static(const XmlElement& item) {
    const auto stat = metadata(item, "Static");
    return stat.present && (!stat.known || same_name(stat.value, "true"));
}

class DocReader {
public:
    explicit DocReader(MsBuildDoc& doc) : doc_(doc) {}

    /// The children of a Project, Choose branch or Target.
    void body(const XmlElement& e, bool certain, bool in_target) {
        for (const auto& c : e.children) {
            const bool here = certain && !c.has_attr("Condition");
            if (same_name(c.name, "PropertyGroup") && !in_target) {
                // A target's is set at build time, after evaluation: it decides no
                // import and no item, so it is not read.
                for (const auto& p : c.children) {
                    doc_.properties.push_back({.name = p.name,
                                               .value = std::string(trim(p.text)),
                                               .certain = here && !p.has_attr("Condition")});
                }
            } else if (same_name(c.name, "ItemGroup")) {
                for (const auto& item : c.children) {
                    this->item(item, here && !item.has_attr("Condition"), in_target);
                }
            } else if (same_name(c.name, "ItemDefinitionGroup")) {
                for (const auto& d : c.children) {
                    definition(d);
                }
            } else if (same_name(c.name, "Choose")) {
                for (const auto& branch : c.children) {
                    body(branch, false, in_target); // When / Otherwise: one of them holds
                }
            } else if (same_name(c.name, "Target")) {
                body(c, false, true); // runs at build time, after evaluation
            } else if (same_name(c.name, "Sdk")) {
                add_sdks(doc_, c.attr("Name"));
            } else if (same_name(c.name, "Import")) {
                import(c);
            } else if (same_name(c.name, "ImportGroup")) {
                for (const auto& i : c.children) {
                    import(i);
                }
            }
        }
    }

private:
    void import(const XmlElement& i) {
        const auto project = i.attr("Project");
        if (i.has_attr("Sdk") && !i.has_attr("Condition") &&
            (same_name(project, "Sdk.props") || same_name(project, "Sdk.targets"))) {
            add_sdks(doc_, i.attr("Sdk"));
        } else {
            doc_.opaque = true;
        }
    }

    /// The operations of items called `name`; null for an item type not read.
    std::vector<ItemOp>* ops(std::string_view name) {
        return same_name(name, "Compile")            ? &doc_.compile
               : same_name(name, "Using")            ? &doc_.usings
               : same_name(name, "ProjectReference") ? &doc_.references
                                                     : nullptr;
    }

    /// `<ItemDefinitionGroup><Using><Alias>`: a default for every item of the type that
    /// does not set its own, wherever it is written: an update of every item, that may
    /// turn off what it does, or make a Using static. One that does neither is none.
    void definition(const XmlElement& d) {
        auto* into = ops(d.name);
        if (into == nullptr || into == &doc_.compile) {
            return;
        }
        const bool is_using = into == &doc_.usings;
        ItemOp op;
        op.update = true;
        op.certain = false;
        op.evaluable = false;
        op.late = true;
        // An item's own metadata wins: a default turns none back on.
        op.does = Tri::no;
        op.names_any = is_using && may_be_static(d);
        if (plain(d, is_using) != Tri::yes || op.names_any) {
            into->push_back(std::move(op));
        }
    }

    void item(const XmlElement& item, bool certain, bool in_target) {
        if (same_name(item.name, "PackageReference") || same_name(item.name, "Reference")) {
            for (auto& name : msbuild_list(item.attr("Include"))) {
                name.erase(std::min(name.find(','), name.size())); // `Lib, Version=1.0.0.0`
                doc_.packages.push_back(std::move(name));
            }
            return;
        }
        auto* into = ops(item.name);
        if (into == nullptr) {
            return;
        }
        const bool is_using = into == &doc_.usings;
        ItemOp op;
        op.late = in_target;
        // A target adds or removes whatever it likes once it runs.
        op.certain = certain && !in_target;
        if (!item.has_attr("Include") && !item.has_attr("Remove")) {
            // Update: changes metadata, not which items there are, but a Using's or a
            // ProjectReference's may change what the item does: off (an alias set), on
            // (an alias cleared, on an item an Include's alias left out), or static.
            if (into == &doc_.compile || !item.has_attr("Update") || !shapes(item, is_using)) {
                return;
            }
            op.update = true;
            op.certain = false; // what it leaves is never claimed for certain
            op.values = msbuild_list(item.attr("Update"));
            op.evaluable = !in_target && msbuild_literal(item.attr("Update"));
            op.does = plain(item, is_using);
            op.names_any = is_using && may_be_static(item);
            into->push_back(std::move(op));
            return;
        }
        op.remove = !item.has_attr("Include");
        const auto list = op.remove ? item.attr("Remove") : item.attr("Include");
        op.values = msbuild_list(list);
        op.excludes = msbuild_list(item.attr("Exclude"));
        op.evaluable = !in_target && msbuild_literal(list) && msbuild_literal(item.attr("Exclude"));
        if (!op.remove && into != &doc_.compile) {
            op.does = plain(item, is_using);
            op.names_any = is_using && may_be_static(item);
        }
        into->push_back(std::move(op));
    }

    MsBuildDoc& doc_;
};

std::vector<std::string_view> segments(std::string_view path) {
    std::vector<std::string_view> out;
    while (!path.empty()) {
        const auto slash = path.find('/');
        out.push_back(path.substr(0, slash));
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    }
    return out;
}

char fold(char c, bool any_case) {
    return any_case && c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

/// One segment against a pattern of `*` and `?`: greedy, backtracking to the last `*`.
bool segment_matches(std::string_view pattern, std::string_view text, bool any_case) {
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (t < text.size()) {
        if (p < pattern.size() &&
            (pattern[p] == '?' || fold(pattern[p], any_case) == fold(text[t], any_case))) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

/// `**` against what it may stand for: memoised, so a pattern of P segments against
/// a path of D costs (P + 1) * (D + 1) steps at most, both within kSegmentBudget.
class GlobMatch {
public:
    GlobMatch(std::span<const std::string_view> pattern, std::span<const std::string_view> path,
              bool any_case)
        : pattern_(pattern), path_(path), any_case_(any_case),
          memo_((pattern.size() + 1) * (path.size() + 1), 0) {}

    bool at(std::size_t p, std::size_t s) {
        auto& m = memo_.at((p * (path_.size() + 1)) + s);
        if (m == 0) {
            m = compute(p, s) ? 1 : 2;
        }
        return m == 1;
    }

private:
    bool compute(std::size_t p, std::size_t s) {
        if (p == pattern_.size()) {
            return s == path_.size();
        }
        if (pattern_[p] == "**") {
            return at(p + 1, s) || (s < path_.size() && at(p, s + 1));
        }
        return s < path_.size() && segment_matches(pattern_[p], path_[s], any_case_) &&
               at(p + 1, s + 1);
    }

    std::span<const std::string_view> pattern_;
    std::span<const std::string_view> path_;
    bool any_case_;
    std::vector<std::uint8_t> memo_; // 0 unknown, 1 match, 2 none
};

/// Past the leading fixed segments, the most a pattern or a path may have: bounds the
/// memo and the recursion of GlobMatch; more answers maybe.
constexpr std::size_t kSegmentBudget = 128;

} // namespace

bool msbuild_literal(std::string_view s) noexcept {
    return s.find("$(") == std::string_view::npos && s.find("@(") == std::string_view::npos &&
           s.find("%(") == std::string_view::npos;
}

std::vector<std::string> msbuild_list(std::string_view list) {
    std::vector<std::string> out;
    while (!list.empty()) {
        const auto semi = list.find(';');
        const auto one = trim(list.substr(0, semi));
        list = semi == std::string_view::npos ? std::string_view{} : list.substr(semi + 1);
        if (!one.empty()) {
            std::string v(one);
            std::ranges::replace(v, '\\', '/');
            out.push_back(std::move(v));
        }
    }
    return out;
}

MsBuildDoc read_msbuild(const XmlElement& project) {
    MsBuildDoc doc;
    if (!same_name(project.name, "Project")) {
        doc.opaque = true; // not an MSBuild project: nothing of it is known
        return doc;
    }
    add_sdks(doc, project.attr("Sdk"));
    DocReader(doc).body(project, true, false);
    return doc;
}

Tri glob_matches(std::string_view pattern, std::string_view path) {
    const auto pat = segments(pattern);
    if (std::ranges::any_of(pat, [](std::string_view s) {
            return s != "**" && s.find("**") != std::string_view::npos;
        })) {
        return Tri::maybe;
    }
    const auto text = segments(path);
    // The segments before the first `**` match one to one: decided before any memo.
    std::size_t k = 0;
    bool exact = true; // so far, in the same case
    for (; k < pat.size() && pat[k] != "**"; ++k) {
        if (k == text.size()) {
            return Tri::no;
        }
        if (!segment_matches(pat[k], text[k], false)) {
            if (!segment_matches(pat[k], text[k], true)) {
                return Tri::no;
            }
            exact = false;
        }
    }
    if (k == pat.size()) {
        return k != text.size() ? Tri::no : exact ? Tri::yes : Tri::maybe;
    }
    const auto rest = std::span(pat).subspan(k);
    const auto under = std::span(text).subspan(k);
    if (rest.size() > kSegmentBudget || under.size() > kSegmentBudget) {
        return Tri::maybe;
    }
    if (exact && GlobMatch(rest, under, false).at(0, 0)) {
        return Tri::yes;
    }
    return GlobMatch(rest, under, true).at(0, 0) ? Tri::maybe : Tri::no;
}

} // namespace ulsp::analysis::resolve
