// Random edits to a project, one save at a time. After each, the graph updated
// in place must say what a graph built afresh from the same files says: every
// edge with the lines it joins, and everything each file's answers depend on.
// That is the whole contract of invalidation; a counter cannot check it.
#ifndef ULSP_TESTS_ANALYSIS_RANDOM_SAVES_HPP
#define ULSP_TESTS_ANALYSIS_RANDOM_SAVES_HPP

#include "project.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::test {

using Project = std::map<std::string, std::string>; // path -> text

/// What `g` answers, one line per edge and per file, ids replaced by paths and lines.
inline std::vector<std::string> answers(const graph::CodeGraph& g, const Project& files) {
    const auto& resolver = g.resolver();
    const auto place = [&](resolve::SymRef at) {
        std::string out(resolver.path(at.file));
        if (at.def != extract::kNone) {
            const auto& facts = resolver.surface(at.file);
            out += ":" + std::string(facts.str(facts.defs.qualified_name[at.def])) + "@" +
                   std::to_string(facts.defs.range[at.def].start_line) + "+" +
                   std::to_string(facts.defs.name_range[at.def].bytes.begin);
        }
        return out;
    };
    std::vector<std::string> out = g.dump_edges();
    for (const auto& [path, text] : files) {
        const auto file = resolver.find(path);
        if (!file) {
            continue; // a build file
        }
        for (const auto& e : resolver.edges(*file)) {
            out.push_back(place({*file, e.from_def}) + " -" +
                          std::string(graph::to_string(e.kind)) + "/" +
                          std::to_string(static_cast<int>(e.provenance)) + "/" +
                          std::to_string(e.candidates) + "-> " + place(e.to));
        }
        for (const auto& k : resolver.keyword_targets(*file)) {
            out.push_back(path + " label " + std::to_string(k.reference) + " -> " +
                          place(k.callee) + " " + std::to_string(k.parameter));
        }
        const auto kept = resolver.resolution(*file);
        std::string line = path + " parked=" + std::to_string(kept.parked) +
                           " over_cap=" + std::to_string(kept.over_cap) +
                           " external=" + std::to_string(kept.external) + " consulted";
        for (const auto& name : kept.consulted) {
            line += " " + name;
        }
        // What a file added later is looked for by: no edge shows one that is missing.
        auto stems = kept.import_stems;
        std::ranges::sort(stems);
        line += " | stems";
        for (const auto& stem : stems) {
            line += " '" + stem + "'";
        }
        for (const auto& import : kept.imports) {
            std::vector<std::string> targets;
            for (const auto t : import.targets) {
                targets.emplace_back(resolver.path(t));
            }
            std::ranges::sort(targets);
            line += " | import '" + import.original + "' as '" + import.implicit_binding + "'" +
                    (import.external ? " external" : "") + (import.wildcard ? " wildcard" : "") +
                    (import.declaring_only ? " declaring_only" : "");
            for (const auto& t : targets) {
                line += " " + t;
            }
        }
        out.push_back(std::move(line));
    }
    std::ranges::sort(out);
    return out;
}

class RandomSaves {
public:
    RandomSaves(Project files, std::uint32_t seed) : files_(std::move(files)), random_(seed) {
        load(graph_, files_);
        for (const auto& [path, text] : files_) {
            if (graph_.resolver().find(path)) {
                paths_.push_back(path);
            }
        }
    }

    bool any() const { return !paths_.empty(); }

    /// One edit, saved and settled. What differs from a fresh graph: empty when right.
    std::string step() {
        const auto what = edit();
        graph_.settle();
        graph::CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
        load(fresh, files_);
        const auto mine = answers(graph_, files_);
        const auto theirs = answers(fresh, files_);
        if (mine == theirs) {
            return {};
        }
        std::vector<std::string> stale;
        std::vector<std::string> missing;
        std::ranges::set_difference(mine, theirs, std::back_inserter(stale));
        std::ranges::set_difference(theirs, mine, std::back_inserter(missing));
        std::string out = what + "\n";
        for (std::size_t i = 0; i < std::min<std::size_t>(stale.size(), 3); ++i) {
            out += "  stale   " + stale[i].substr(0, 300) + "\n";
        }
        for (std::size_t i = 0; i < std::min<std::size_t>(missing.size(), 3); ++i) {
            out += "  missing " + missing[i].substr(0, 300) + "\n";
        }
        return out;
    }

    const std::string& text(const std::string& path) const { return files_.at(path); }

    std::vector<std::string> edges() const { return graph_.dump_edges(); }

    std::uint64_t files_resolved() const { return graph_.resolver().stats().files_resolved; }

    /// The last edit put in a comment or a blank line and nothing else.
    bool only_shifted() const { return only_shifted_; }

private:
    using Lines = std::vector<std::string>;

    std::size_t below(std::size_t n) { return n == 0 ? 0 : random_() % n; }

    const std::string& pick() { return paths_[below(paths_.size())]; }

    static Lines split(const std::string& text) {
        Lines out;
        for (std::size_t at = 0;;) {
            const auto end = text.find('\n', at);
            out.push_back(text.substr(at, end == std::string::npos ? end : end - at));
            if (end == std::string::npos) {
                return out;
            }
            at = end + 1;
        }
    }

    /// What surrounds a name to declare a function of it.
    static std::pair<std::string, std::string> function_syntax(std::string_view language) {
        static const std::map<std::string, std::pair<std::string, std::string>, std::less<>>
            kSyntax{{"c", {"int ", "();"}},
                    {"cpp", {"int ", "();"}},
                    {"elixir", {"def ", "(), do: 1"}},
                    {"go", {"func ", "() {}"}},
                    {"kotlin", {"fun ", "() {}"}},
                    {"lua", {"function ", "() end"}},
                    {"python", {"def ", "(): pass"}},
                    {"ruby", {"def ", "()\nend"}},
                    {"rust", {"fn ", "() {}"}},
                    {"swift", {"func ", "() {}"}}};
        const auto at = kSyntax.find(language);
        return at == kSyntax.end() ? std::pair<std::string, std::string>{"function ", "() {}"}
                                   : at->second;
    }

    static std::string join(const Lines& lines) {
        std::string out;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            out += (i == 0 ? "" : "\n") + lines[i];
        }
        return out;
    }

    static bool is_import(const std::string& line) {
        constexpr std::array kWords{"#include", "using",   "import", "require", "from",
                                    "use ",     "  alias", "alias",  "include", "  include"};
        return std::ranges::any_of(kWords, [&](const char* w) { return line.starts_with(w); });
    }

    /// One declaration's access word: another one, gone, or put there.
    void change_access(Lines& lines) {
        static const std::array<std::pair<std::string, std::string>, 7> kWords{
            {{"public ", "private "},
             {"private ", ""},
             {"defp ", "def "},
             {"def ", "defp "},
             {"func ", "public func "},
             {"fun ", "private fun "},
             {"struct ", "public struct "}}};
        for (auto line = lines.begin() + static_cast<std::ptrdiff_t>(below(lines.size()));
             line != lines.end(); ++line) {
            const auto at = std::min(line->find_first_not_of(' '), line->size());
            for (const auto& [from, to] : kWords) {
                if (line->compare(at, from.size(), from) == 0) {
                    line->replace(at, from.size(), to);
                    return;
                }
            }
        }
    }

    std::string edit() {
        only_shifted_ = false;
        const std::string path = pick();
        auto lines = split(files_[path]);
        const auto at = static_cast<std::ptrdiff_t>(below(lines.size()));
        const auto here = lines.begin() + at;
        const auto language = graph_.resolver().surface(*graph_.resolver().find(path)).language;
        const bool hash = language == "python" || language == "ruby" || language == "elixir";
        const std::string remark = language == "lua" ? "-- " : hash ? "# " : "// ";
        std::string what;
        const bool levels = language == "swift" || language == "elixir" || language == "kotlin";
        auto which = random_() % (language == "cpp" || path.ends_with(".h") ? 18
                                  : levels                                  ? 15
                                                                            : 13);
        which += levels && which > 12 ? 5 : 0;
        switch (which) {
        case 0:
        case 1:
            what = "a comment line";
            lines.insert(here, remark + "a remark " + std::to_string(random_() % 1000));
            only_shifted_ = true;
            break;
        case 2:
            what = "blank lines";
            lines.insert(here, 1 + below(3), "");
            only_shifted_ = true;
            break;
        case 3:
            what = "a longer comment at a line's end";
            *here += " " + remark + "said";
            break;
        case 4:
            what = "a line deleted";
            lines.erase(here);
            break;
        case 5: {
            what = "two lines swapped";
            std::swap(*here, lines[below(lines.size())]);
            break;
        }
        case 6:
            what = "a line repeated elsewhere";
            lines.insert(here, lines[below(lines.size())]);
            break;
        case 7: { // an import, or another file's, moved, removed or added
            what = "an import";
            Lines imports;
            std::erase_if(lines, [&](const std::string& line) {
                const bool one = imports.empty() && is_import(line) && below(2) == 0;
                if (one) {
                    imports.push_back(line);
                }
                return one;
            });
            for (const auto& line : split(files_[pick()])) {
                if (is_import(line) && below(3) == 0) {
                    imports.push_back(line);
                }
            }
            if (!imports.empty() && below(3) != 0) {
                lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(below(lines.size() + 1)),
                             imports[below(imports.size())]);
            }
            break;
        }
        case 8: { // the first block that names a scope, opened a second time
            what = "a scope opened again";
            const auto opens = std::ranges::find_if(lines, [](const std::string& line) {
                return (line.starts_with("namespace ") || line.starts_with("extension ")) &&
                       line.find('{') != std::string::npos;
            });
            if (opens != lines.end()) {
                const auto again = opens->substr(0, opens->find('{')) + "{ }";
                lines.insert(lines.begin() + at, again);
            }
            break;
        }
        case 9: { // in or at the edge of the closure or block a variable is typed in
            what = "around a typed variable's block";
            const auto& facts = graph_.resolver().surface(*graph_.resolver().find(path));
            auto text = files_[path];
            if (facts.bindings.region.empty()) {
                break;
            }
            const auto region = facts.bindings.region[below(facts.bindings.region.size())];
            const auto edge = below(2) == 0 ? region.begin : region.end;
            const auto line = std::min(text.find('\n', edge), text.size());
            text.insert(line,
                        below(2) == 0 ? "\n" + remark + "here" : "\n" + lines[below(lines.size())]);
            lines = split(text);
            break;
        }
        case 10: { // a file's name taken by a copy of another
            what = "a file added";
            const auto name = "added" + std::to_string(added_++) + path.substr(path.rfind('.'));
            const auto dir = path.substr(0, path.rfind('/') + 1);
            files_[dir + name] = files_[path];
            paths_.push_back(dir + name);
            feed(graph_, dir + name, files_[dir + name]);
            return what + " " + dir + name;
        }
        case 11: { // and one gone, or back
            if (gone_ && below(2) == 0) {
                const auto [back, text] = *std::exchange(gone_, std::nullopt);
                files_[back] = text;
                paths_.push_back(back);
                feed(graph_, back, text);
                return "a file back " + back;
            }
            if (gone_ || paths_.size() < 3) {
                return "nothing";
            }
            gone_ = {path, files_[path]};
            files_.erase(path);
            std::erase(paths_, path);
            graph_.remove(path);
            return "a file removed " + path;
        }
        case 13:
        case 14:
        case 15: { // the construct that makes a `.h` C++, in or out
            what = "the header's language";
            const std::string marker = "template <> struct Marker<int>;";
            if (std::erase(lines, marker) == 0) {
                lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(below(lines.size() + 1)),
                             marker);
            }
            break;
        }
        case 16:
        case 17: { // what a call passes or a function takes
            what = "an argument list";
            static constexpr std::array kLists{"()", "(1)", "(int a)", "(int a, int b = 2)"};
            const std::string list = kLists[below(kLists.size())];
            for (const auto* from : kLists) {
                if (const auto found = here->find(from); found != std::string::npos) {
                    here->replace(found, std::string_view(from).size(), list);
                    break;
                }
            }
            break;
        }
        case 18:
        case 19: // who may see a declaration
            what = "an access level";
            change_access(lines);
            break;
        default: { // a name this file uses, declared in front of its use
            what = "a name declared";
            const auto& facts = graph_.resolver().surface(*graph_.resolver().find(path));
            const auto& other = graph_.resolver().surface(*graph_.resolver().find(pick()));
            if (other.refs.size() != 0 && below(2) == 0) { // perhaps one nothing declares yet
                const auto name = other.str(other.refs.name[below(other.refs.size())]);
                const auto [keyword, end] = function_syntax(language);
                lines.insert(below(2) == 0 ? lines.end() : here, keyword + std::string(name) + end);
            } else if (facts.defs.size() != 0) {
                const auto name = facts.str(facts.defs.name[below(facts.defs.size())]);
                const bool cpp = language == "cpp" || language == "c";
                lines.insert(here, (cpp ? "  int " : "  ") + std::string(name) + " = 1" +
                                       (hash ? "" : ";"));
            }
            break;
        }
        }
        files_[path] = join(lines);
        feed(graph_, path, files_[path]);
        return what + " in " + path;
    }

    Project files_;
    std::mt19937 random_;
    graph::CodeGraph graph_{ulsp::analysis::parse::LanguageRegistry::builtin()};
    std::vector<std::string> paths_;
    std::optional<std::pair<std::string, std::string>> gone_;
    int added_ = 0;
    bool only_shifted_ = false;
};

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_RANDOM_SAVES_HPP
