#include "engine/index/index_snapshot.hpp"

#include "analysis/search/query_parse.hpp"
#include "engine/core/error.hpp"

#include <utility>

namespace ulsp::indexer {
namespace {

/// Past this many rows appended since the name index was built, a lookup
/// rebuilds it rather than scanning them.
constexpr analysis::index::Row max_name_delta = 8192;

/// The search a cache saved for exactly this model's table; null when there
/// is none or it does not fit (checksummed, yet another table's: rebuilt).
std::unique_ptr<analysis::search::SymbolSearch> saved_search(const ReadModel& m) {
    if (m.saved_search.empty()) {
        return nullptr;
    }
    try {
        return std::make_unique<analysis::search::SymbolSearch>(m.table, m.saved_search);
    } catch (const core::InvariantError&) {
        return nullptr;
    }
}

} // namespace

std::shared_ptr<const IndexSnapshot> IndexSnapshot::make(std::shared_ptr<const ReadModel> model,
                                                         IndexStatus status,
                                                         const IndexSnapshot* previous) {
    if (model == nullptr) {
        throw core::InvariantError("indexer::IndexSnapshot::make", "no read model",
                                   "publish a model, an empty one for an empty index");
    }
    auto snap = std::make_shared<IndexSnapshot>();
    snap->status_ = std::move(status);
    auto body = std::make_shared<Body>();
    body->model = std::move(model);
    if (previous != nullptr && previous->model().lineage == body->model->lineage) {
        const std::scoped_lock lock(previous->body_->names_mutex);
        body->names = previous->body_->names; // rows only grow: still valid below `upto`
    }
    snap->body_ = std::move(body);
    return snap;
}

std::shared_ptr<const IndexSnapshot> IndexSnapshot::restatus(const IndexSnapshot& from,
                                                             IndexStatus status) {
    auto snap = std::make_shared<IndexSnapshot>();
    snap->status_ = std::move(status);
    snap->body_ = from.body_;
    return snap;
}

analysis::index::RowRange IndexSnapshot::rows_of_file(std::uint32_t file) const {
    return model().table.rows_of(model().records.at(file)->path);
}

const analysis::search::SymbolSearch& IndexSnapshot::search() const {
    const Body& b = *body_;
    std::call_once(b.search_once, [&b] {
        const ReadModel& m = *b.model;
        b.search = saved_search(m);
        if (b.search == nullptr) {
            b.search = std::make_unique<analysis::search::SymbolSearch>(m.table);
        }
    });
    return *b.search;
}

std::shared_ptr<const IndexSnapshot::NameIndex> IndexSnapshot::names() const {
    const Body& b = *body_;
    const auto& table = b.model->table;
    const auto rows = static_cast<analysis::index::Row>(table.size());
    const std::scoped_lock lock(b.names_mutex);
    if (b.names == nullptr || b.names->upto > rows || rows - b.names->upto > max_name_delta) {
        auto names = std::make_shared<NameIndex>();
        for (analysis::index::Row r = 0; r < rows; ++r) {
            if (table.live(r)) {
                names->index.add(r, table.name(r));
            }
        }
        names->index.finish();
        names->upto = rows;
        b.names = std::move(names);
    }
    return b.names;
}

std::vector<analysis::index::Row> IndexSnapshot::exact(std::string_view name) const {
    if (!model().saved_search.empty()) {
        // The cache saved the search for exactly this table: its prefix index
        // answers without sorting every name again.
        return search().exact(name);
    }
    const auto names = this->names();
    const auto& table = model().table;
    std::vector<analysis::index::Row> out;
    for (const auto r : names->index.exact(name)) {
        if (table.live(r)) {
            out.push_back(r);
        }
    }
    const auto rows = static_cast<analysis::index::Row>(table.size());
    if (names->upto < rows) {
        const auto want = analysis::search::normalize(name);
        for (auto r = names->upto; r < rows; ++r) {
            if (table.live(r) && analysis::search::normalize(table.name(r)) == want) {
                out.push_back(r);
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
