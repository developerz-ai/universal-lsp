#include "engine/index/index_snapshot.hpp"

#include "analysis/search/query_parse.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {
namespace {

/// Past this many rows appended since the name index was built, a lookup
/// rebuilds it rather than scanning them.
constexpr analysis::index::Row max_name_delta = 8192;

/// What `read(table, bytes)` makes of the search a cache saved for exactly
/// this model's table; empty when there is none or it does not fit
/// (checksummed, yet another table's: rebuilt).
template <class Read>
auto from_saved_search(const ReadModel& m,
                       Read&& read) -> std::optional<decltype(read(m.table, std::string_view{}))> {
    if (m.saved_search.empty()) {
        return std::nullopt;
    }
    try {
        std::string scratch;
        return read(m.table, cache::decode_cold_block(m.saved_search, scratch));
    } catch (const cache::CacheRejected&) {
        return std::nullopt;
    } catch (const core::InvariantError&) {
        return std::nullopt;
    }
}

/// The index in `slot` when it covers all but at most `max_name_delta` of
/// `rows`; else one `build(rows)` makes, installed for the next caller. The
/// build runs outside `mutex`: `IndexSnapshot::make` takes that mutex to
/// share the index with the next version, and a commit must never wait for a
/// lookup's scan. Two lookups racing may both build; the second install is a
/// harmless overwrite with an equal index.
template <class Index, class Build>
std::shared_ptr<const Index> shared_index(std::mutex& mutex, std::shared_ptr<const Index>& slot,
                                          analysis::index::Row rows, Build&& build) {
    const auto fresh = [rows](const std::shared_ptr<const Index>& index) {
        return index != nullptr && index->upto <= rows && rows - index->upto <= max_name_delta;
    };
    {
        const std::scoped_lock lock(mutex);
        if (fresh(slot)) {
            return slot;
        }
    }
    std::shared_ptr<const Index> built = build(rows);
    const std::scoped_lock lock(mutex);
    if (!fresh(slot)) {
        slot = built;
    }
    return slot;
}

} // namespace

std::shared_ptr<const IndexSnapshot>
IndexSnapshot::make(std::shared_ptr<const ReadModel> model, IndexStatus status,
                    const IndexSnapshot* previous,
                    std::shared_ptr<const analysis::parse::LanguageRegistry> languages) {
    if (model == nullptr || languages == nullptr) {
        throw core::InvariantError("indexer::IndexSnapshot::make", "no read model or no languages",
                                   "publish a model, an empty one for an empty index, and the "
                                   "languages it was extracted with");
    }
    auto snap = std::make_shared<IndexSnapshot>();
    snap->status_ = status;
    auto body = std::make_shared<Body>();
    body->model = std::move(model);
    body->languages = std::move(languages);
    if (previous != nullptr && previous->model().lineage == body->model->lineage) {
        // Rows only grow within a lineage: indexes stay valid below their `upto`.
        {
            const std::scoped_lock lock(previous->body_->names_mutex);
            body->names = previous->body_->names;
        }
        {
            const std::scoped_lock lock(previous->body_->jvm_types_mutex);
            body->jvm_types = previous->body_->jvm_types;
        }
        const std::scoped_lock lock(previous->body_->handles_mutex);
        body->handles = previous->body_->handles;
    }
    snap->body_ = std::move(body);
    return snap;
}

std::shared_ptr<const IndexSnapshot> IndexSnapshot::restatus(const IndexSnapshot& from,
                                                             IndexStatus status) {
    auto snap = std::make_shared<IndexSnapshot>();
    snap->status_ = status;
    snap->body_ = from.body_;
    return snap;
}

analysis::index::RowRange IndexSnapshot::rows_of_file(std::uint32_t file) const {
    return model().table.rows_of(model().records.at(file)->path);
}

const analysis::search::SymbolSearch& IndexSnapshot::search() const {
    const Body& b = *body_;
    b.search_once.call([&b] {
        const ReadModel& m = *b.model;
        using analysis::search::SymbolSearch;
        auto saved = from_saved_search(m, [](const auto& table, std::string_view bytes) {
            return std::make_unique<SymbolSearch>(table, bytes);
        });
        b.search = saved ? std::move(*saved) : std::make_unique<SymbolSearch>(m.table);
        b.search_ready.store(true, std::memory_order_release);
    });
    return *b.search;
}

std::shared_ptr<const IndexSnapshot::NameIndex> IndexSnapshot::names() const {
    const Body& b = *body_;
    const auto& table = b.model->table;
    return shared_index(b.names_mutex, b.names, static_cast<analysis::index::Row>(table.size()),
                        [&](analysis::index::Row rows) {
                            auto names = std::make_shared<NameIndex>();
                            names->upto = rows;
                            // The cache saved the names of exactly this table, sorted.
                            if (auto saved = from_saved_search(
                                    *b.model, analysis::search::SymbolSearch::saved_names)) {
                                names->index = std::move(*saved);
                                return names;
                            }
                            for (analysis::index::Row r = 0; r < rows; ++r) {
                                if (table.live(r)) {
                                    names->index.add(r, table.name(r));
                                }
                            }
                            names->index.finish();
                            return names;
                        });
}

std::shared_ptr<const IndexSnapshot::HandleIndex> IndexSnapshot::handles() const {
    const Body& b = *body_;
    const auto& table = b.model->table;
    return shared_index(b.handles_mutex, b.handles, static_cast<analysis::index::Row>(table.size()),
                        [&](analysis::index::Row rows) {
                            auto handles = std::make_shared<HandleIndex>();
                            handles->entries.reserve(table.live_count());
                            for (analysis::index::Row r = 0; r < rows; ++r) {
                                if (table.live(r)) {
                                    handles->entries.emplace_back(table.key(r).hash().high, r);
                                }
                            }
                            std::ranges::sort(handles->entries);
                            handles->upto = rows;
                            return handles;
                        });
}

std::vector<analysis::index::Row> IndexSnapshot::with_handle(std::string_view hex) const {
    constexpr std::size_t max_digits = 32;
    constexpr std::size_t word_digits = 16;
    const auto is_hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    if (hex.empty() || hex.size() > max_digits || !std::ranges::all_of(hex, is_hex)) {
        return {};
    }
    const auto& table = model().table;
    const auto matches = [&](analysis::index::Row r) {
        return table.key(r).handle(static_cast<unsigned>(hex.size())).substr(1) == hex;
    };
    // The prefix as a range of the high word: its digits, then all zeros / all ones.
    const std::size_t high_digits = std::min(hex.size(), word_digits);
    std::uint64_t value = 0;
    std::from_chars(hex.data(), hex.data() + high_digits, value, 16);
    const auto spare = static_cast<unsigned>(4 * (word_digits - high_digits));
    const std::uint64_t lo = value << spare;
    const std::uint64_t hi = spare == 0 ? lo : lo | ((std::uint64_t{1} << spare) - 1);
    const auto index = handles();
    std::vector<analysis::index::Row> out;
    for (auto it = std::ranges::lower_bound(index->entries, lo, {},
                                            [](const auto& e) { return e.first; });
         it != index->entries.end() && it->first <= hi; ++it) {
        if (table.live(it->second) && (hex.size() <= word_digits || matches(it->second))) {
            out.push_back(it->second);
        }
    }
    const auto rows = static_cast<analysis::index::Row>(table.size());
    for (auto r = index->upto; r < rows; ++r) {
        if (table.live(r) && matches(r)) {
            out.push_back(r);
        }
    }
    return out;
}

std::vector<analysis::index::Row> IndexSnapshot::exact(std::string_view name) const {
    if (search_loaded()) {
        return body_->search->exact(name); // loaded already, names and all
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

std::vector<analysis::index::Row> IndexSnapshot::exact_jvm_type(std::string_view qualified) const {
    using analysis::index::Row;
    if (qualified.empty()) {
        return {};
    }
    const auto& model = *body_->model;
    const auto& table = model.table;
    const auto rows = static_cast<Row>(table.size());
    const auto key = [&](Row row) {
        const auto language = table.language(row);
        const auto kind = table.kind[row];
        using analysis::graph::NodeKind;
        if ((language != "java" && language != "kotlin") ||
            (kind != NodeKind::class_ && kind != NodeKind::interface && kind != NodeKind::type)) {
            return std::string{};
        }
        const auto& record = model.records[model.row_file[row]];
        return qualified_jvm_type(record->extracted->surface(), model.row_def[row]);
    };
    const auto index = shared_index(body_->jvm_types_mutex, body_->jvm_types, rows, [&](Row upto) {
        auto initial = std::make_shared<NameIndex>();
        for (Row row = 0; row < upto; ++row) {
            if (table.live(row)) {
                const auto name = key(row);
                if (!name.empty()) {
                    initial->index.add(row, name);
                }
            }
        }
        initial->index.finish();
        initial->upto = upto;
        return initial;
    });
    std::vector<Row> out;
    const auto append_match = [&](Row row) {
        if (table.live(row) && key(row) == qualified) {
            out.push_back(row);
        }
    };
    for (const Row row : index->index.exact(qualified)) {
        append_match(row);
    }
    for (auto row = index->upto; row < rows; ++row) {
        append_match(row);
    }
    return out;
}

} // namespace ulsp::indexer
