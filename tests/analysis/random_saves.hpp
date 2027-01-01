// After each save, the changed graph must answer like a fresh one and wait for every
// dependency the fresh graph waits for. Waiting for more is only work.
#ifndef ULSP_TESTS_ANALYSIS_RANDOM_SAVES_HPP
#define ULSP_TESTS_ANALYSIS_RANDOM_SAVES_HPP

#include "fresh_graph.hpp"
#include "restored.hpp"
#include "save_replay.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::test {

class RandomSaves {
public:
    enum class Version { v1, v2 };

    RandomSaves(Project files, std::uint32_t seed, Start start, Version version = Version::v1)
        : files_(std::move(files)), random_(seed), start_(start), version_(version), seed_(seed),
          initial_(version == Version::v2 ? files_ : Project{}) {
        load(*graph_, files_, extracted_);
        for (const auto& [path, text] : files_) {
            if (graph_->resolver().find(path)) {
                paths_.push_back(path);
            }
        }
        start_again();
    }

    bool any() const { return !paths_.empty(); }

    /// Make one save batch and settle once. Return what differs from a fresh graph.
    std::string step(int edits = 1) {
        if (version_ == Version::v2) {
            return head_step(edits);
        }
        const auto before = files_;
        auto what = edit();
        for (int more = 1; more < edits; ++more) {
            what += ", " + edit();
        }
        const auto wrong = settle(edits > 1);
        return wrong.empty() ? wrong : heading() + ": " + what + "\n" + wrong + texts(before);
    }

    /// A concrete save, without drawing from the RNG. Discard the run on an invalid batch.
    std::optional<std::string> replay_save(const SaveReplay::value_type& batch) {
        for (const auto& edit : batch) {
            if (!apply(edit)) {
                return std::nullopt;
            }
        }
        return batch.empty() ? std::nullopt : std::optional{settle(batch.size() > 1)};
    }

    static bool reproduces(const Project& initial, Start start, const SaveReplay& sequence,
                           const std::function<std::string(const Project&)>& mismatch,
                           std::string_view wanted) {
        RandomSaves run(initial, 0, start);
        for (const auto& batch : sequence) {
            const auto wrong = run.replay_save(batch);
            if (!wrong) {
                return false;
            }
            const auto why = mismatch ? mismatch(run.files_) : *wrong;
            if (!why.empty()) {
                return &batch == &sequence.back() && why.substr(0, why.find('\n')) == wanted;
            }
        }
        return false;
    }

    const std::string& text(const std::string& path) const { return files_.at(path); }

    const SaveReplay& replay() const { return replay_; }

    std::vector<std::string> edges() const { return graph_->dump_edges(); }

    std::size_t files_resolved() const { return resolved_; }

    bool only_shifted() const { return only_shifted_; }

private:
    using Lines = std::vector<std::string>;

    std::string heading() const {
        return std::string(version_ == Version::v1 ? "v1 seed " : "v2 seed ") +
               std::to_string(seed_) + (start_ == Start::restored ? " restored" : " extracted");
    }

    std::string settle(bool batch) {
        const auto resolved = graph_->settle();
        for (const auto file : resolved) {
            unlabelled_.erase(std::string(graph_->resolver().path(file)));
        }
        resolved_ = resolved.size();
        const auto wrong = differs(*graph_, files_, unlabelled_, extracted_);
        // The clean comparison reads the graph; periodically restore it to exercise cold saves.
        if (++steps_ % 3 != 0 || batch) {
            start_again();
        }
        return wrong;
    }

    bool apply(const HeadEdit& edit) {
        const auto at = files_.find(edit.path);
        if (at == files_.end() || !apply_head_edit(at->second, edit)) {
            return false;
        }
        feed(*graph_, edit.path, at->second, extracted_);
        return true;
    }

    std::string head_step(int edits) {
        std::vector<HeadEdit> choices;
        for (const auto& path : paths_) {
            const auto& f = graph_->resolver().surface(*graph_->resolver().find(path));
            if (f.language != "typescript") {
                continue;
            }
            for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
                const auto name = f.str(f.defs.name[d]);
                const auto bytes = f.defs.name_range[d].bytes;
                if (f.defs.kind[d] == extract::DefKind::function && !name.empty() &&
                    std::ranges::all_of(name, [](char c) { return c >= 'a' && c <= 'z'; }) &&
                    files_.at(path).substr(bytes.begin, bytes.end - bytes.begin) == name) {
                    choices.push_back(
                        {path, bytes.begin, std::string(name), std::string(name) + "z"});
                }
            }
        }
        if (edits <= 0 || choices.empty()) {
            return heading() + ": no declaration head edits available\n" + describe_replay(replay_);
        }
        auto& batch = replay_.emplace_back();
        for (int i = 0; i < edits && !choices.empty(); ++i) {
            const auto edit = choices[below(choices.size())];
            batch.push_back(edit);
            std::erase_if(choices, [&](const HeadEdit& other) { return other.path == edit.path; });
        }
        const auto wrong = replay_save(batch);
        if (!wrong) {
            return heading() + ": invalid extracted head edit\n" + describe_replay(replay_);
        }
        if (wrong->empty()) {
            return {};
        }
        const auto first = wrong->substr(0, wrong->find('\n'));
        const auto reproduces_first = [&](const SaveReplay& trial) {
            return reproduces(initial_, start_, trial, {}, first);
        };
        const auto report = heading() + ", failing save " + std::to_string(steps_) + "\n" + *wrong;
        if (!reproduces_first(replay_)) {
            return report + "full trace did not reproduce the first disagreement\n" +
                   describe_replay(replay_);
        }
        return report + "deletion-minimal replay:\n" +
               describe_replay(minimize_saves(replay_, reproduces_first));
    }

    /// Print the before and after texts for a V1 failure.
    std::string texts(const Project& before) const {
        std::string out;
        for (const auto& [path, text] : before) {
            const auto now = files_.find(path);
            if (now == files_.end() || now->second != text) {
                out += "==== " + path + ", before\n" + text + "\n";
            }
        }
        for (const auto& [path, text] : files_) {
            out += "==== " + path + "\n" + text + "\n";
        }
        return out;
    }

    void start_again() {
        if (start_ == Start::restored) {
            graph_ = restored(*graph_, files_, extracted_);
            unlabelled_ = {paths_.begin(), paths_.end()};
        }
    }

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

    /// The word one declaration begins with, of those that say who sees it and how it is
    /// reached: another one, gone, or one more in front.
    void change_access(Lines& lines) {
        static const std::map<std::string, std::vector<std::string>, std::less<>> kWords{
            {"public ", {"private ", "", "internal ", "public static "}},
            {"private ", {"", "public "}},
            {"protected ", {"private ", "public "}},
            {"internal ", {"public ", ""}},
            {"static ", {""}},
            {"final ", {""}},
            {"pub ", {"", "pub(crate) "}},
            {"export ", {""}},
            {"local ", {""}},
            {"defp ", {"def "}},
            {"def ", {"defp ", "def self."}},
            {"func ", {"public func ", "private func ", "static func "}},
            {"fun ", {"private fun ", "internal fun "}},
            {"fn ", {"pub fn "}},
            {"mod ", {"pub mod "}},
            {"struct ", {"public struct ", "pub struct "}},
            {"protocol ", {"public protocol ", "class "}},
            {"class ", {"public class ", "interface ", "final class ", "export class "}},
            {"interface ", {"class ", "public interface "}},
            {"function ", {"export function ", "local function ", "static function "}}};
        const auto from = below(lines.size());
        for (std::size_t i = 0; i < lines.size(); ++i) {
            auto& line = lines[(from + i) % lines.size()];
            const auto at = std::min(line.find_first_not_of(" \t"), line.size());
            const auto word = kWords.find(line.substr(at, line.find(' ', at) + 1 - at));
            if (word != kWords.end()) {
                line.replace(at, word->first.size(), word->second[below(word->second.size())]);
                return;
            }
        }
    }

    /// A path no file has, beside `path`: one nothing asks for, one that stands for its
    /// directory, or one an import of the project spells and may be waiting for.
    std::string path_to_add(const std::string& path) {
        const auto dir = path.substr(0, path.rfind('/') + 1);
        const auto dot = path.rfind('.');
        const auto extension = dot == std::string::npos ? ".rb" : path.substr(dot); // a Gemfile
        std::string stem;
        const auto& facts = graph_->resolver().surface(*graph_->resolver().find(pick()));
        if (const auto which = below(3); which == 1) {
            static constexpr std::array kEntries{"index", "__init__", "mod", "init", "lib", "main"};
            stem = kEntries[below(kEntries.size())];
        } else if (which == 2 && facts.imports.size() != 0) {
            const std::string spec(facts.str(facts.imports.spec[below(facts.imports.size())]));
            const auto name = [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-';
            };
            const auto end = std::ranges::find_if(spec.rbegin(), spec.rend(), name).base();
            const auto begin =
                std::ranges::find_if_not(std::make_reverse_iterator(end), spec.rend(), name).base();
            stem.assign(begin, end);
            stem += !stem.empty() && below(3) == 0 ? "/index" : "";
        }
        std::string added = dir + stem + extension;
        if (stem.empty() || files_.contains(added)) {
            added = dir + "added" + std::to_string(added_++) + extension;
        }
        return added;
    }

    std::string edit() {
        only_shifted_ = false;
        const std::string path = pick();
        auto lines = split(files_[path]);
        const auto at = static_cast<std::ptrdiff_t>(below(lines.size()));
        const auto here = lines.begin() + at;
        const auto language = graph_->resolver().surface(*graph_->resolver().find(path)).language;
        const bool hash = language == "python" || language == "ruby" || language == "elixir";
        const std::string remark = language == "lua" ? "-- " : hash ? "# " : "// ";
        std::string what;
        const bool cpp = language == "cpp" || path.ends_with(".h");
        auto which = random_() % (cpp ? 18 : 15);
        which += !cpp && which > 12 ? 5 : 0;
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
                // One by one: each compiler has its own order for the arguments of a call, and with
                // it a seed was another run of edits.
                const auto one = imports[below(imports.size())];
                const auto to = static_cast<std::ptrdiff_t>(below(lines.size() + 1));
                lines.insert(lines.begin() + to, one);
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
            const auto& facts = graph_->resolver().surface(*graph_->resolver().find(path));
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
            const std::string added = path_to_add(path);
            files_[added] = files_[path];
            paths_.push_back(added);
            feed(*graph_, added, files_[added], extracted_);
            return "a file added " + added;
        }
        case 11: { // and one gone, or back
            if (gone_ && below(2) == 0) {
                const auto [back, text] = *std::exchange(gone_, std::nullopt);
                files_[back] = text;
                paths_.push_back(back);
                feed(*graph_, back, text, extracted_);
                return "a file back " + back;
            }
            if (gone_ || paths_.size() < 3) {
                return "nothing";
            }
            gone_ = {path, files_[path]};
            files_.erase(path);
            std::erase(paths_, path);
            graph_->remove(path);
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
            const auto& facts = graph_->resolver().surface(*graph_->resolver().find(path));
            const auto& other = graph_->resolver().surface(*graph_->resolver().find(pick()));
            if (other.refs.size() != 0 && below(2) == 0) { // perhaps one nothing declares yet
                const auto name = other.str(other.refs.name[below(other.refs.size())]);
                const auto [keyword, end] = function_syntax(language);
                lines.insert(below(2) == 0 ? lines.end() : here, keyword + std::string(name) + end);
            } else if (facts.defs.size() != 0) {
                const auto name = facts.str(facts.defs.name[below(facts.defs.size())]);
                const bool typed = language == "cpp" || language == "c";
                lines.insert(here, (typed ? "  int " : "  ") + std::string(name) + " = 1" +
                                       (hash ? "" : ";"));
            }
            break;
        }
        }
        files_[path] = join(lines);
        feed(*graph_, path, files_[path], extracted_);
        return what + " in " + path;
    }

    Project files_;
    ExtractedFiles extracted_;
    std::mt19937 random_;
    Start start_;
    Version version_;
    std::uint32_t seed_;
    Project initial_;
    SaveReplay replay_;
    std::unique_ptr<graph::CodeGraph> graph_ =
        std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
    std::set<std::string> unlabelled_;
    int steps_ = 0;
    std::vector<std::string> paths_;
    std::optional<std::pair<std::string, std::string>> gone_;
    int added_ = 0;
    bool only_shifted_ = false;
    std::size_t resolved_ = 0;
};

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_RANDOM_SAVES_HPP
