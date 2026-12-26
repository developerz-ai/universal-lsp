// A container that several files open: a Ruby class, a C++ namespace, the parts of a C#
// `partial` type. Each place is a definition of its own in the index and no edge joins them, so
// a question by name asks here which of them are one (indexer::named_symbols).
//
// Two definitions are one container when they have one full name and one kind, their
// language's plugin says that such a kind may be opened again (plugin.lua `reopened`, or the
// modifier `partial` on each part), its files share that name (`receivers.unseen_names`), and
// one package has both. All else are two of one name, which the asker has to choose from: a
// refusal costs a second question, an answer about two things at once is wrong.
//
// Not for a write: index/symbol_parts.hpp proves the parts a rename has to change.
#ifndef ULSP_ENGINE_SRC_INDEX_REOPENED_HPP
#define ULSP_ENGINE_SRC_INDEX_REOPENED_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <vector>

namespace ulsp::indexer {

/// Whether the language of `row` lets another file open what it defines again.
bool may_reopen(const IndexSnapshot& snap, analysis::index::Row row);

/// Which of `rows` are places of one container, for each that has several: positions in `rows`.
std::vector<std::vector<std::size_t>> reopened(const IndexSnapshot& snap,
                                               const std::vector<analysis::index::Row>& rows);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_REOPENED_HPP
