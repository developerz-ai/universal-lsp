// A multi-file project for the resolution suites: files in memory or under a
// fixture directory, extracted and fed to a CodeGraph the way the engine will.
#ifndef ULSP_TESTS_ANALYSIS_PROJECT_HPP
#define ULSP_TESTS_ANALYSIS_PROJECT_HPP

#include "analysis/graph/code_graph.hpp"
#include "support.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace ulsp::analysis::test {

/// The workspace root fixtures pretend to live at (compile_commands.json).
inline constexpr const char* kFixtureRoot = "/ws";

inline const parse::Language* detect(const std::string& path, const std::string& text) {
    return parse::LanguageRegistry::builtin().detect(path, text);
}

/// The facts of files, extracted again only for another text: for a suite that builds a graph
/// of the same files over and over, whose subject is what is made of the facts.
class ExtractedFiles {
public:
    std::shared_ptr<const extract::FileFacts> of(const std::string& path, const std::string& text,
                                                 const parse::Language& language) {
        auto& kept = files_[path];
        if (!kept.facts || kept.text != text || kept.language != &language) {
            kept = {text, &language,
                    std::make_shared<const extract::FileFacts>(extract(language.id(), text))};
        }
        return kept.facts;
    }

private:
    struct Kept {
        std::string text;
        const parse::Language* language = nullptr;
        std::shared_ptr<const extract::FileFacts> facts;
    };

    std::map<std::string, Kept> files_; // the last text of each
};

/// Feeds one file: a build file goes to the resolver's config, a source file
/// is extracted and upserted. Anything else is ignored.
inline void feed(graph::CodeGraph& g, const std::string& path, const std::string& text,
                 ExtractedFiles& extracted) {
    if (resolve::Resolver::is_config(path)) {
        (void)g.set_config(path, text).value();
        return;
    }
    if (const auto* lang = detect(path, text)) {
        g.upsert(path, resolve::in_memory(extracted.of(path, text, *lang)));
    }
}

inline void feed(graph::CodeGraph& g, const std::string& path, const std::string& text) {
    ExtractedFiles once;
    feed(g, path, text, once);
}

/// path -> content, in path order (deterministic FileIds).
inline std::map<std::string, std::string> read_tree(const std::filesystem::path& dir) {
    std::map<std::string, std::string> files;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir)) {
        if (!e.is_regular_file() || e.path().filename().string().starts_with("_")) {
            continue;
        }
        files[std::filesystem::relative(e.path(), dir).generic_string()] =
            read_file(e.path().string());
    }
    return files;
}

inline void load(graph::CodeGraph& g, const std::map<std::string, std::string>& files,
                 ExtractedFiles& extracted) {
    for (const auto& [path, text] : files) {
        if (resolve::Resolver::is_config(path)) {
            feed(g, path, text, extracted);
        }
    }
    for (const auto& [path, text] : files) {
        if (!resolve::Resolver::is_config(path)) {
            feed(g, path, text, extracted);
        }
    }
    g.settle();
}

/// The same with the sources from the last path to the first: their ids, and the entries of each
/// name, are the other way round.
inline void load_backwards(graph::CodeGraph& g, const std::map<std::string, std::string>& files,
                           ExtractedFiles& extracted) {
    for (const auto& [path, text] : files) {
        if (resolve::Resolver::is_config(path)) {
            feed(g, path, text, extracted);
        }
    }
    for (auto file = files.rbegin(); file != files.rend(); ++file) {
        if (!resolve::Resolver::is_config(file->first)) {
            feed(g, file->first, file->second, extracted);
        }
    }
    g.settle();
}

inline void load(graph::CodeGraph& g, const std::map<std::string, std::string>& files) {
    ExtractedFiles once;
    load(g, files, once);
}

/// Edges minus `contains` (structure is pinned by the FileFacts goldens).
inline std::string reference_edges(const graph::CodeGraph& g) {
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.find(" -contains[") == std::string::npos) {
            out += line + '\n';
        }
    }
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_PROJECT_HPP
