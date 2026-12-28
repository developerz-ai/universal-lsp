// A graph the way a daemon or a CLI question starts with one: over what a cache kept. A file's
// facts are its surface alone until it is resolved again, and their references have other rows
// there than in the facts of the same text just extracted.
#ifndef ULSP_TESTS_ANALYSIS_RESTORED_HPP
#define ULSP_TESTS_ANALYSIS_RESTORED_HPP

#include "analysis/extract/block_scopes.hpp"
#include "project.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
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

/// What a cache keeps of a graph, as a warm start has it (indexer::SavedIndex): sources in path
/// order, their ids rewritten to that order.
class SavedProject : public graph::SavedGraph {
public:
    using FileId = resolve::FileId;
    using SymRef = resolve::SymRef;
    using GraphId = graph::GraphId;

    /// `g`, settled from `files`.
    SavedProject(const graph::CodeGraph& g, const std::map<std::string, std::string>& files,
                 ExtractedFiles& extracted)
        : node_end_(g.sink().node_end()) {
        const auto& resolver = g.resolver();
        std::map<FileId, FileId> ids;
        for (const auto& [path, text] : files) {
            if (const auto file = resolver.find(path)) {
                ids.emplace(*file, static_cast<FileId>(ids.size()));
            }
        }
        for (const auto& [path, text] : files) {
            if (const auto file = resolver.find(path)) {
                auto facts = std::make_shared<const CachedFacts>(
                    extracted.of(path, text, *detect(path, text)));
                add(g, *file, path, std::move(facts), ids);
            }
        }
    }

    FileId files() const override { return static_cast<FileId>(files_.size()); }

    std::string_view path(FileId file) const override { return files_.at(file).path; }

    std::string_view language(FileId file) const override {
        return files_.at(file).facts->surface().language;
    }

    std::shared_ptr<const resolve::FactsSource> facts(FileId file) const override {
        return files_.at(file).facts;
    }

    resolve::FileResolution resolution(FileId file) const override {
        return files_.at(file).resolution;
    }

    /// Never "maybe" of a word that is not there: who asks by the wrong name gets no file.
    bool may_have(FileId file, std::string_view name) const override {
        const auto facts = files_.at(file).facts->full();
        const auto has = [&](const std::vector<extract::StrRef>& names) {
            return std::ranges::any_of(names, [&](extract::StrRef each) {
                return facts->str(each).find(name) != std::string_view::npos;
            });
        };
        return has(facts->defs.name) || has(facts->refs.name) || has(facts->refs.receiver_type) ||
               has(facts->imports.bound_names) || has(facts->imports.exported_names) ||
               has(facts->imports.spec);
    }

    bool sets_autoload(FileId file) const override {
        return resolve::sets_autoload(files_.at(file).facts->surface());
    }

    bool provides(FileId file) const override {
        return std::ranges::any_of(files_.at(file).facts->surface().tests.kind, extract::provides);
    }

    std::uint32_t package(FileId file) const override {
        return resolve::package_key(files_.at(file).facts->surface().package);
    }

    bool found_by_no_name(FileId file) const override {
        return resolve::found_by_no_name(files_.at(file).facts->surface());
    }

    void add_named(std::string_view name, std::vector<Def>& out) const override {
        add_of(named_, name, out);
    }

    void add_qualified(std::string_view name, std::vector<Def>& out) const override {
        add_of(qualified_, name, out);
    }

    void add_consulting(std::string_view name, std::vector<FileId>& out) const override {
        add_of(consulting_, name, out);
    }

    void add_waiting(std::string_view stem, std::vector<FileId>& out) const override {
        add_of(waiting_, stem, out);
    }

    void add_importers(FileId file, std::vector<FileId>& out) const override {
        for (FileId from = 0; from < files_.size(); ++from) {
            const auto& imports = files_[from].resolution.imports;
            if (from != file && std::ranges::any_of(imports, [&](const auto& import) {
                    return std::ranges::find(import.targets, file) != import.targets.end();
                })) {
                out.push_back(from);
            }
        }
    }

    bool knows(std::string_view name) const override {
        return named_.contains(name) || qualified_.contains(name) || consulting_.contains(name);
    }

    GraphId node_end() const override { return node_end_; }

    std::size_t node_count() const override { return symbols_.size(); }

    std::size_t edge_count() const override { return edges_; }

    std::vector<GraphId> nodes(FileId file) const override { return files_.at(file).nodes; }

    GraphId node(SymRef ref) const override {
        return files_.at(ref.file).nodes.at(ref.def == extract::kNone ? 0 : ref.def + 1);
    }

    std::optional<SymRef> symbol_of(GraphId node) const override {
        const auto at = symbols_.find(node);
        return at == symbols_.end() ? std::nullopt : std::optional(at->second);
    }

    graph::NodeKind kind(GraphId node) const override {
        const auto ref = symbols_.at(node);
        return ref.def == extract::kNone
                   ? graph::NodeKind::file
                   : graph::node_kind(files_[ref.file].facts->surface().defs.kind[ref.def]);
    }

    void add_edges(GraphId node, std::vector<graph::EdgeEnds>& out) const override {
        if (const auto at = touching_.find(node); at != touching_.end()) {
            out.insert(out.end(), at->second.begin(), at->second.end());
        }
    }

private:
    struct File {
        std::string path;
        std::shared_ptr<const CachedFacts> facts;
        resolve::FileResolution resolution;
        std::vector<GraphId> nodes;
    };

    template <class T>
    using ByName = std::map<std::string, std::vector<T>, std::less<>>;

    template <class T>
    static void add_of(const ByName<T>& all, std::string_view name, std::vector<T>& out) {
        if (const auto at = all.find(name); at != all.end()) {
            out.insert(out.end(), at->second.begin(), at->second.end());
        }
    }

    static bool in_a_body(const extract::Defs& defs, std::uint32_t def) {
        for (auto p = defs.parent[def]; p != extract::kNone; p = defs.parent[p]) {
            if (extract::callable(defs.kind[p])) {
                return true;
            }
        }
        return false;
    }

    void add(const graph::CodeGraph& g, FileId file, const std::string& path,
             std::shared_ptr<const CachedFacts> facts, const std::map<FileId, FileId>& ids) {
        const auto id = static_cast<FileId>(files_.size());
        auto resolution = g.resolver().resolution(file);
        for (auto& edge : resolution.edges) {
            edge.to.file = ids.at(edge.to.file);
        }
        for (auto& import : resolution.imports) {
            for (auto& target : import.targets) {
                target = ids.at(target);
            }
        }
        for (const auto& name : resolution.consulted) {
            consulting_[name].push_back(id);
        }
        for (const auto& stem : resolution.import_stems) {
            if (auto& files = waiting_[stem]; files.empty() || files.back() != id) {
                files.push_back(id); // two imports may have one stem
            }
        }
        const auto nodes = g.materializer().nodes(file);
        const auto& defs = facts->surface().defs;
        for (std::uint32_t n = 0; n < nodes.size(); ++n) {
            symbols_.emplace(nodes[n], SymRef{id, n == 0 ? extract::kNone : n - 1});
            for (const auto e : g.sink().incident_edges(nodes[n])) {
                touching_[nodes[n]].push_back(g.sink().edge(e));
            }
            edges_ += g.sink().out_edges(nodes[n]).size();
        }
        const auto confined = extract::confined(facts->surface());
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (std::ranges::binary_search(confined, d)) {
                continue;
            }
            const auto around = defs.parent[d];
            const Def def{.ref = {id, d},
                          .kind = defs.kind[d],
                          .global = !in_a_body(defs, d),
                          .extension = (defs.modifiers[d] & extract::modifier::receiver) != 0,
                          .of_interface = defs.kind[d] == extract::DefKind::method &&
                                          around != extract::kNone &&
                                          defs.kind[around] == extract::DefKind::interface};
            named_[std::string(facts->surface().str(defs.name[d]))].push_back(def);
            qualified_[std::string(facts->surface().str(defs.qualified_name[d]))].push_back(def);
        }
        files_.push_back({path, std::move(facts), std::move(resolution), nodes});
    }

    GraphId node_end_;
    std::vector<File> files_;
    std::map<GraphId, SymRef> symbols_;
    std::map<GraphId, std::vector<graph::EdgeEnds>> touching_;
    std::size_t edges_ = 0;
    ByName<Def> named_;
    ByName<Def> qualified_;
    ByName<FileId> consulting_;
    ByName<FileId> waiting_;
};

/// `g`, settled from `files`, saved and attached to as the engine does it (LiveIndex::attach):
/// build files first, then all sources at once.
inline std::unique_ptr<graph::CodeGraph> restored(const graph::CodeGraph& g,
                                                  const std::map<std::string, std::string>& files,
                                                  ExtractedFiles& extracted) {
    auto out = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
    for (const auto& [path, text] : files) {
        if (resolve::Resolver::is_config(path)) {
            (void)out->restore_config(path, text).value();
        }
    }
    out->attach(std::make_shared<const SavedProject>(g, files, extracted));
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_RESTORED_HPP
