#include "index/asked_arity.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <string>
#include <system_error>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::Arity;

std::optional<Arity> arity(const IndexSnapshot& snap, Row row) {
    return analysis::extract::counts_arguments(snap.symbols().language(row))
               ? analysis::extract::arity_of(snap.files()[snap.row_file(row)]->extracted->surface(),
                                             snap.row_def(row))
               : std::nullopt;
}

} // namespace

std::optional<AskedArity> arity_written(std::string_view spec) {
    const auto slash = spec.rfind('/');
    if (slash == std::string_view::npos || slash == 0) {
        return std::nullopt;
    }
    AskedArity out{.name = spec.substr(0, slash)};
    const auto digits = spec.substr(slash + 1);
    const auto* const end = digits.data() + digits.size();
    const auto [read, error] = std::from_chars(digits.data(), end, out.count);
    return error == std::errc() && read == end ? std::optional(out) : std::nullopt;
}

void keep_arity(const IndexSnapshot& snap, unsigned count, std::vector<Row>& rows) {
    const auto& t = snap.symbols();
    std::map<std::pair<std::string_view, unsigned>, unsigned> least; // of each function
    for (const auto row : rows) {
        if (const auto takes = arity(snap, row)) {
            const auto known =
                least.try_emplace({t.qualified_name(row), takes->most}, takes->least).first;
            known->second = std::min(known->second, takes->least);
        }
    }
    std::erase_if(rows, [&](Row row) {
        const auto takes = arity(snap, row);
        return !takes || count > takes->most ||
               count < least.at({t.qualified_name(row), takes->most});
    });
}

std::vector<std::string> arities(const IndexSnapshot& snap, std::span<const Row> rows) {
    std::vector<std::string> out;
    for (const auto row : rows) {
        if (const auto takes = arity(snap, row)) {
            auto name =
                std::string(snap.symbols().qualified_name(row)) + "/" + std::to_string(takes->most);
            if (std::ranges::find(out, name) == out.end()) {
                out.push_back(std::move(name));
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
