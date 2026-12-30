// One save of a project, and the updated graph against a fresh one: a row of a table says what
// is there, what the save writes, and what that changes for the files it does not write.
#ifndef ULSP_TESTS_ANALYSIS_ONE_SAVE_HPP
#define ULSP_TESTS_ANALYSIS_ONE_SAVE_HPP

#include "fresh_graph.hpp"
#include "restored.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <ostream>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::test {

struct Save {
    /// For the files it does not write. A save that changes nothing there is a row where a fresh
    /// graph would note something else, by the order in which it asks for the same.
    enum class Changes : std::uint8_t { answers, waits, nothing };

    friend void PrintTo(const Save& save, std::ostream* out) { *out << save.name; }

    std::string name;
    Project before;
    /// What the save writes, in this order; a file without text is gone.
    std::vector<std::pair<std::string, std::string>> written;
    Changes changes = Changes::answers;
};

/// What `files` say of the project: their edges, and what their names and imports came to. Of
/// several definitions of one name in a file, which one is meant, not at what line.
inline std::vector<std::string> says(const graph::CodeGraph& g, const Project& files) {
    const auto& resolver = g.resolver();
    const auto named = [&](resolve::SymRef at) {
        std::string out(resolver.path(at.file));
        if (at.def != extract::kNone) {
            const auto& facts = resolver.surface(at.file);
            const auto& names = facts.defs.qualified_name;
            const auto name = facts.str(names[at.def]);
            const auto nth = std::ranges::count(std::span(names).first(at.def), name,
                                                [&](extract::StrRef n) { return facts.str(n); });
            out += ":" + std::string(name) + "#" + std::to_string(nth);
        }
        return out;
    };
    std::vector<std::string> out;
    for (const auto& [path, text] : files) {
        const auto file = resolver.find(path);
        if (!file) {
            continue; // a build file
        }
        for (const auto& e : resolver.edges(*file)) {
            out.push_back(named({*file, e.from_def}) + " -" +
                          std::string(graph::to_string(e.kind)) + "/" +
                          std::to_string(static_cast<int>(e.provenance)) + "/" +
                          std::to_string(e.candidates) + "-> " + named(e.to));
        }
        const auto kept = resolver.resolution(*file);
        out.push_back(path + " parked=" + std::to_string(kept.parked) +
                      " external=" + std::to_string(kept.external));
        for (const auto& import : kept.imports) {
            for (const auto target : import.targets) {
                out.push_back(path + " imports " + std::string(resolver.path(target)));
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

inline void leaves_what_a_fresh_graph_says(const Save& save, Start start) {
    auto files = save.before;
    ExtractedFiles extracted;
    auto graph = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
    load(*graph, files, extracted);
    std::set<std::string> unlabelled;
    if (start == Start::restored) {
        graph = restored(*graph, files, extracted);
        std::ranges::copy(files | std::views::keys, std::inserter(unlabelled, unlabelled.end()));
    }
    auto& updated = *graph;
    auto others = files; // the save writes none of them
    for (const auto& [path, text] : save.written) {
        others.erase(path);
    }
    const auto told = [&] {
        auto out = waits(updated, others);
        if (save.changes != Save::Changes::waits) {
            auto said = says(updated, others);
            if (save.changes == Save::Changes::answers) {
                return said;
            }
            std::ranges::move(said, std::back_inserter(out));
        }
        return out;
    };
    const auto before = told();
    for (const auto& [path, text] : save.written) {
        if (text.empty()) {
            updated.remove(path);
            files.erase(path);
        } else {
            files[path] = text;
            feed(updated, path, text, extracted);
        }
    }
    for (const auto file : updated.settle()) {
        unlabelled.erase(std::string(updated.resolver().path(file)));
    }
    EXPECT_EQ(differs(updated, files, unlabelled, extracted), "");
    if (save.changes == Save::Changes::nothing) {
        EXPECT_EQ(told(), before);
    } else {
        EXPECT_NE(told(), before) << "the save changes nothing for the other files: this row can "
                                     "find no stale answer";
    }
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_ONE_SAVE_HPP
