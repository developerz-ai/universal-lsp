// What a diff takes away (engine/index/gone.hpp), said one way by `impact` over MCP and on the
// command line:
//
//   function Delta (till/till.go:7 before the diff), still written at desk/desk_test.go:8,
//   till/delta_test.go:5
//   2 more of which no use was found: Till.shut, Till.total
#ifndef ULSP_ENGINE_RENDER_GONE_HPP
#define ULSP_ENGINE_RENDER_GONE_HPP

#include "engine/index/gone.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/render/answers.hpp"

#include <string>
#include <vector>

namespace ulsp::render {

/// The lines above, each definition that code still writes in one of its own.
std::vector<std::string> gone_lines(const indexer::IndexSnapshot& snap, const indexer::Gone& gone);

/// `3 definitions are gone, 1 of them still written in 2 files`, and what was not looked at; "" for
/// a diff that takes none.
std::string gone_count(const indexer::Gone& gone);

/// `what the diff takes out of 2 files was not looked for in time`, that not every file was asked
/// who writes it, or both; "" of a search that is whole.
std::string gone_unread(const indexer::Gone& gone);

/// `data.gone`, `gone_unread` and `gone_cut`.
void add_gone(const indexer::IndexSnapshot& snap, const indexer::Gone& gone, JsonOut out);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_GONE_HPP
