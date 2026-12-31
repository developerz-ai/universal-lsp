// Why `ulsp affected` and `impact` name the tests, and the changes, that they name: in the same
// words for all of them.
#ifndef ULSP_ENGINE_RENDER_AFFECTED_HPP
#define ULSP_ENGINE_RENDER_AFFECTED_HPP

#include "engine/index/affected.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/queries.hpp"

#include <string>
#include <vector>

namespace ulsp::render {

/// Whether certain edges alone lead there.
bool proven(const indexer::Doubt& doubt);

/// Doubt::guessed by its name, a file by its path; empty where nothing was guessed.
std::string guessed(const indexer::IndexSnapshot& snap, const indexer::Doubt& doubt);

/// Why the list is every test file: the reason that says most, and how many others were met.
/// `unknown`: the changed paths that are in no index. `changed`: what the diff says; of it `cut`
/// and `gone` are asked. `bounded`: AffectedAsk::outside was given.
std::string why_every_test(const indexer::IndexSnapshot& snap,
                           const std::vector<std::string>& unknown,
                           const indexer::DiffSeeds& changed,
                           const std::vector<indexer::Doubt>& doubts, bool bounded);

/// `33 of all 40 test files are selected`: said of a list that is not every test and nearly reads
/// like it, 20 or more and over half of those there are, when proven edges lead to fewer. "" for
/// any other. How many of them an answer has, a limit or a page says.
std::string most_tests(const indexer::AffectedTests& tests);

/// `src/big.js is over the size limit of the index, and writes the name of ..`, of the files of
/// AffectedTests::too_large; "" for none.
std::string too_large(const std::vector<std::string>& files);

/// `the lines of the diff are not those of a.py as it is indexed: every definition of it is taken
/// as changed`, of the `files` of indexer::DiffSeeds::taken_whole; "" for none.
std::string taken_whole(const std::vector<std::string>& files);

/// `the diff is cut short at a.py: ...`, of the `files` of indexer::DiffSeeds::cut; "" for none.
std::string cut_short(const std::vector<std::string>& files);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_AFFECTED_HPP
