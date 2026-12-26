// A checkpoint's index as the committer goes on from it (analysis::graph::SavedGraph): the read
// model says what nodes, names and edges there are, the RESOLVE section what each file's last
// resolution told. Opening one reads no file's facts and builds no graph.
#ifndef ULSP_ENGINE_SRC_INDEX_SAVED_INDEX_HPP
#define ULSP_ENGINE_SRC_INDEX_SAVED_INDEX_HPP

#include "analysis/graph/saved_graph.hpp"
#include "engine/cache/stored_resolutions.hpp"
#include "engine/core/error.hpp"
#include "engine/index/read_model.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string_view>
#include <tuple>
#include <vector>

namespace ulsp::indexer {

class SavedIndex final : public analysis::graph::SavedGraph {
public:
    using FileId = analysis::resolve::FileId;
    using SymRef = analysis::resolve::SymRef;
    using GraphId = analysis::graph::GraphId;

    /// Throws InvariantError when `resolutions` are not those of the model's source records.
    SavedIndex(std::shared_ptr<const ReadModel> model,
               std::shared_ptr<const cache::StoredResolutions> resolutions, GraphId node_end);

    FileId files() const override { return static_cast<FileId>(records_.size()); }

    std::string_view path(FileId file) const override { return record(file).path; }

    std::string_view language(FileId file) const override { return record(file).language(); }

    std::shared_ptr<const analysis::resolve::FactsSource> facts(FileId file) const override {
        return record(file).extracted;
    }

    analysis::resolve::FileResolution resolution(FileId file) const override {
        auto out = resolutions_->resolution(file);
        for (const auto& site : record(file).resolved.registered_calls) {
            const auto target = symbol_of(site.target_node);
            if (!target || target->def == analysis::extract::kNone) {
                throw core::InvariantError("indexer::SavedIndex::resolution",
                                           "registered call has no live definition",
                                           "save call sites with their target nodes");
            }
            out.registered_calls.push_back({site.reference, *target, site.certain});
        }
        std::ranges::sort(out.registered_calls, {}, [](const auto& site) {
            return std::tuple{site.reference, site.target.file, site.target.def};
        });
        return out;
    }

    bool may_have(FileId file, std::string_view name) const override;

    bool sets_autoload(FileId file) const override {
        return record(file).extracted->summary().sets_autoload;
    }

    bool provides(FileId file) const override { return record(file).extracted->summary().provides; }

    void add_named(std::string_view name, std::vector<Def>& out) const override;
    void add_qualified(std::string_view name, std::vector<Def>& out) const override;
    void add_consulting(std::string_view name, std::vector<FileId>& out) const override;
    void add_waiting(std::string_view stem, std::vector<FileId>& out) const override;
    void add_importers(FileId file, std::vector<FileId>& out) const override;
    bool knows(std::string_view name) const override;

    GraphId node_end() const override { return node_end_; }

    std::size_t node_count() const override { return model_->graph.live_count(); }

    std::size_t edge_count() const override { return model_->graph.edge_count(); }

    std::vector<GraphId> nodes(FileId file) const override;
    GraphId node(SymRef ref) const override;
    std::optional<SymRef> symbol_of(GraphId node) const override;
    analysis::graph::NodeKind kind(GraphId node) const override;
    void add_edges(GraphId node, std::vector<analysis::graph::EdgeEnds>& out) const override;

private:
    /// The live rows under each string of the table's store.
    struct Rows {
        std::vector<std::uint32_t> first;
        std::vector<analysis::index::Row> rows;
    };

    static Rows rows_by(const analysis::index::SymbolTable& table,
                        const core::CowArray<analysis::Sid>& name, std::size_t strings);

    const FileRecord& record(FileId file) const { return *model_->records()[records_.at(file)]; }

    void add_rows(const Rows& by, std::string_view name, std::vector<Def>& out) const;
    std::uint32_t dense(GraphId node) const;

    std::shared_ptr<const ReadModel> model_;
    std::shared_ptr<const cache::StoredResolutions> resolutions_;
    GraphId node_end_;
    std::vector<std::uint32_t> records_; // by file, its place in the model's records
    std::vector<FileId> files_;          // and the other way; kNoFile for a config
    Rows by_name_;
    Rows by_qname_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SAVED_INDEX_HPP
