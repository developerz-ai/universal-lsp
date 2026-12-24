// A graph the way a daemon or a CLI question starts with one: restored from what a cache
// kept. A file's facts are its surface alone until it is resolved again, and their
// references have other rows there than in the facts of the same text just extracted.
#ifndef ULSP_TESTS_ANALYSIS_RESTORED_HPP
#define ULSP_TESTS_ANALYSIS_RESTORED_HPP

#include "project.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::test {

/// Where a graph that is updated comes from.
enum class Start : std::uint8_t { extracted, restored };

/// Facts as the engine's cache gives them (indexer::Extracted).
class CachedFacts final : public resolve::FactsSource {
public:
    explicit CachedFacts(std::shared_ptr<const extract::FileFacts> facts)
        : full_(std::move(facts)), surface_(*full_) {
        resolve::reduce_to_surface(surface_);
    }

    const extract::FileFacts& surface() const override { return surface_; }

    std::shared_ptr<const extract::FileFacts> full() const override { return full_; }

private:
    std::shared_ptr<const extract::FileFacts> full_;
    extract::FileFacts surface_;
};

/// `g`, settled from `files`, saved and restored as the engine does it (LiveIndex::restore):
/// build files first, then sources in path order, their ids rewritten to that order.
inline std::unique_ptr<graph::CodeGraph> restored(const graph::CodeGraph& g,
                                                  const std::map<std::string, std::string>& files,
                                                  ExtractedFiles& extracted) {
    const auto& resolver = g.resolver();
    auto out = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
    std::map<resolve::FileId, resolve::FileId> ids;
    for (const auto& [path, text] : files) {
        if (const auto file = resolver.find(path)) {
            ids.emplace(*file, static_cast<resolve::FileId>(ids.size()));
        }
    }
    out->begin_restore(g.sink().node_end(), ids.size());
    for (const auto& [path, text] : files) {
        if (resolve::Resolver::is_config(path)) {
            (void)out->restore_config(path, text).value();
        }
    }
    for (const auto& [path, text] : files) {
        const auto file = resolver.find(path);
        if (!file) {
            continue;
        }
        auto resolution = resolver.resolution(*file);
        for (auto& edge : resolution.edges) {
            edge.to.file = ids.at(edge.to.file);
        }
        for (auto& import : resolution.imports) {
            for (auto& target : import.targets) {
                target = ids.at(target);
            }
        }
        std::vector<graph::GraphId> defs;
        for (std::uint32_t d = 0; d < resolver.surface(*file).defs.size(); ++d) {
            defs.push_back(g.materializer().node({*file, d}));
        }
        out->restore(
            path,
            std::make_shared<const CachedFacts>(extracted.of(path, text, *detect(path, text))),
            std::move(resolution), g.materializer().node({*file, extract::kNone}), defs);
    }
    for (const auto& [file, id] : ids) {
        out->restore_edges(id);
    }
    out->finish_restore();
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_RESTORED_HPP
