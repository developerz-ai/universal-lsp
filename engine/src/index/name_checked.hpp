// What makes a place a question that is else taken for another's (NameVerdict::presumed). The type
// that a value is written with has no such member; but a function that asks what the value is,
// `if (door is Till) door.open()`, knows more than that.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_CHECKED_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_CHECKED_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <functional>
#include <string_view>

namespace ulsp::indexer {

/// The outermost function of `facts` around `begin`; what stands in none has all `size` bytes.
analysis::extract::Span function_around(const analysis::extract::FileFacts& facts,
                                        std::uint32_t begin, std::uint32_t size);

/// Whether `code` names a type of this workspace that `related` says is the one that has the
/// subject, or one of its kin.
bool names_its_type(const IndexSnapshot& snap, std::string_view code,
                    const std::function<bool(std::string_view type)>& related);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_CHECKED_HPP
