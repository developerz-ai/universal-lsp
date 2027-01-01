#ifndef ULSP_ENGINE_SRC_INDEX_MUTATION_SAFETY_HPP
#define ULSP_ENGINE_SRC_INDEX_MUTATION_SAFETY_HPP

#include "engine/edit/text_edit.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace ulsp::indexer {

/// The blocking evidence and its one-based source line, not necessarily at the definition.
struct MutationBlocker {
    std::string reason;
    std::string path;
    std::uint32_t line = 1;

    std::string message() const;
};

/// The exact definition; ranges in facts refer to text, including for a live editor buffer.
struct MutationDefinition {
    const analysis::extract::FileFacts& facts;
    std::uint32_t def;
    std::string_view path;
    std::string_view text;
};

/// Compare the semantic name without its Rust or C# escape, but write the spelling requested.
std::string_view rename_identity(std::string_view language, std::string_view spelling);
bool rename_identifier(std::string_view language, std::string_view spelling);
analysis::extract::Span rename_span(std::string_view language, std::string_view text,
                                    analysis::extract::Span span);
/// The edition of this snapshot's Rust file, zero when unknown.
std::uint16_t rename_edition(const IndexSnapshot* snap, std::string_view language,
                             std::optional<std::uint32_t> file);
/// Validate half-open byte edits against this exact text. On success, edits are sorted,
/// deduplicated and include any source escape prefix in the replaced range.
std::optional<MutationBlocker> rename_targets(const analysis::parse::Language& language,
                                              std::string_view path, std::string_view text,
                                              std::vector<edit::TextEdit>& edits,
                                              std::uint16_t edition, const std::stop_token& stop);
std::optional<MutationBlocker> java_rename_file(const analysis::parse::Language& language,
                                                const MutationDefinition& from,
                                                std::string_view destination,
                                                const std::stop_token& stop);

std::string_view mutation_node_hazard(const MutationDefinition& from, const std::string& path,
                                      std::string_view text, std::string_view language,
                                      TSNode node);

std::optional<MutationBlocker> mutation_hook(const analysis::parse::Language& language,
                                             const MutationDefinition& definition,
                                             std::optional<std::string_view> destination,
                                             const std::stop_token& stop);
std::optional<MutationBlocker> mutation_uses(const IndexSnapshot& snap,
                                             std::span<const MutationDefinition> definitions,
                                             const NameScan& scan,
                                             std::optional<std::string_view> destination = {});
/// No destination means delete. A rename also checks the entity parts of its family.
std::optional<MutationBlocker> mutation_blocker(const IndexSnapshot& snap, analysis::index::Row row,
                                                std::optional<std::string_view> destination,
                                                const NameScan& scan,
                                                std::span<const std::uint32_t> family = {});

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_MUTATION_SAFETY_HPP
