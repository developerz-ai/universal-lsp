#include "msbuild.hpp"

#include <algorithm>
#include <cstddef>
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

class DocReader {
public:
    explicit DocReader(MsBuildDoc& doc) : doc_(doc) {}

    /// The children of a Project, Choose branch or Target.
    void body(const XmlElement& e, bool certain, bool in_target) {
        for (const auto& c : e.children) {
            const bool here = certain && !c.has_attr("Condition");
            if (same_name(c.name, "PropertyGroup")) {
                for (const auto& p : c.children) {
                    doc_.properties.push_back({.name = p.name,
                                               .value = std::string(trim(p.text)),
                                               .certain = here && !p.has_attr("Condition")});
                }
            } else if (same_name(c.name, "ItemGroup")) {
                for (const auto& item : c.children) {
                    this->item(item, here && !item.has_attr("Condition"), in_target);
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

    void item(const XmlElement& item, bool certain, bool in_target) {
        const bool compile = same_name(item.name, "Compile");
        if (!compile && !same_name(item.name, "Using")) {
            return;
        }
        ItemOp op;
        op.remove = item.has_attr("Remove") && !item.has_attr("Include");
        const auto list = op.remove ? item.attr("Remove") : item.attr("Include");
        if (!op.remove && !item.has_attr("Include")) {
            return; // Update: changes metadata, not which items there are
        }
        op.values = msbuild_list(list);
        op.excludes = msbuild_list(item.attr("Exclude"));
        op.certain = certain && !in_target;
        // A target adds or removes whatever it likes once it runs.
        op.evaluable = !in_target && msbuild_literal(list) && msbuild_literal(item.attr("Exclude"));
        if (compile) {
            doc_.compile.push_back(std::move(op));
            return;
        }
        if (item.has_attr("Alias")) {
            return; // `global using X = N;`: binds a name, brings no extension
        }
        if (!item.attr("Static").empty() && !same_name(item.attr("Static"), "false")) {
            op.evaluable = false; // `global using static N.C;`: not modelled
        }
        doc_.usings.push_back(std::move(op));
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

class GlobMatch {
public:
    GlobMatch(const std::vector<std::string_view>& pattern,
              const std::vector<std::string_view>& path, bool any_case)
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

    const std::vector<std::string_view>& pattern_;
    const std::vector<std::string_view>& path_;
    bool any_case_;
    std::vector<std::uint8_t> memo_; // 0 unknown, 1 match, 2 none
};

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
    if (GlobMatch(pat, text, false).at(0, 0)) {
        return Tri::yes;
    }
    return GlobMatch(pat, text, true).at(0, 0) ? Tri::maybe : Tri::no;
}

} // namespace ulsp::analysis::resolve
