// What a diff takes away (engine/index/gone.hpp), said one way by `impact` over MCP and on the
// command line:
//
//   function Delta (till/till.go:7 before the diff), still written at desk/desk_test.go:8,
//   till/delta_test.go:5
//   2 more that no code writes: Till.shut, Till.total
#ifndef ULSP_ENGINE_RENDER_GONE_HPP
#define ULSP_ENGINE_RENDER_GONE_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/queries.hpp"
#include "engine/render/answers.hpp"

#include <span>
#include <string>
#include <vector>

namespace ulsp::render {

/// The lines above, each definition that code still writes in one of its own.
std::vector<std::string> gone_lines(const indexer::IndexSnapshot& snap,
                                    std::span<const indexer::GoneDefinition> gone);

/// `3 definitions are gone, 1 of them still written in 2 files`, and what was not looked at; "" for
/// a diff that takes none.
std::string gone_count(const indexer::DiffSeeds& changed);

/// `data.gone` and `gone_unread`.
void add_gone(const indexer::IndexSnapshot& snap, const indexer::DiffSeeds& changed, JsonOut out);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_GONE_HPP
