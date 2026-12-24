// A recorded JSON document that only grows: what docs/engine/stability.md promises for a
// major version, held against what the code says now.
//
// A name that is gone, or whose value changed, fails and is never recorded over. An
// addition or another wording fails too, but `bin/dev golden contract` takes it in.
#ifndef ULSP_TESTS_ENGINE_CONTRACT_RECORDED_HPP
#define ULSP_TESTS_ENGINE_CONTRACT_RECORDED_HPP

#include "engine/rpc/json.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

/// Every value of `json` by its path: `tools[explore].inputSchema.properties.query.type`.
/// An object of an array goes by its `name` (else its `code` or place), a string of an
/// array by itself: neither has an order, but for `operands`, whose `place` is a value too.
std::map<std::string, std::string> flatten(const rpc::JsonValue& json);

/// What a client of `recorded` meets in `now` and did not ask for: a line each.
std::vector<std::string> broken(std::string_view recorded, std::string_view now);

/// `now` is what `file` records, or this fails and says which it is and what to do.
void expect_recorded(const std::filesystem::path& file, std::string_view now);

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CONTRACT_RECORDED_HPP
