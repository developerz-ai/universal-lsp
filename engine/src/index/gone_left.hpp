// What became of the definitions that a file had before a diff (engine/index/gone.hpp), by what the
// index has of the file. Of a whole text the whole names say it. Of the few lines that the hunks
// have, `open` may be any `open` of the file, unless they show what it was in.
#ifndef ULSP_ENGINE_SRC_INDEX_GONE_LEFT_HPP
#define ULSP_ENGINE_SRC_INDEX_GONE_LEFT_HPP

#include "analysis/extract/file_facts.hpp"
#include "index/diff_lines.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ulsp::indexer {

enum class Fate : std::uint8_t {
    stays,
    moved, // it is in the file that the diff renames this one to, and who names it by its file
           // fails
    gone,
    unclear, // the file has one of the name, which may be this one or another
};

/// The simple name of the type or the module that `def` is in; "" for none.
std::string_view owner_in(const analysis::extract::FileFacts& facts, std::uint32_t def);

class LeftOfFile {
public:
    using FileFacts = analysis::extract::FileFacts;

    /// `before`: the definitions of `text`. `left`: what the index has of the file; null for
    /// nothing. `now`: of the one that it was renamed to; null where it was not, or where who names
    /// what is in it says the same as before. `after` reads EarlierText::after, and is asked once
    /// at most; nullopt: there was no time. All have to outlive it.
    LeftOfFile(const FileFacts& before, const EarlierText& text, const FileFacts* left,
               const FileFacts* now, std::function<std::optional<FileFacts>()> after);

    Fate of(std::uint32_t def);

    /// Whether the text shows what `def` is in, or that it is in nothing.
    bool placed(std::uint32_t def) const;

private:
    bool goes(std::uint32_t def) const;
    bool stands(std::uint32_t def) const;
    bool put_back(std::uint32_t def);

    const FileFacts& before_;
    const EarlierText& text_;
    const FileFacts* held_; // `left`, or else `now`
    Fate held_is_ = Fate::stays;
    std::function<std::optional<FileFacts>()> after_;
    std::unordered_set<std::string_view> whole_names_;
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> called_; // in `held_`
    /// By simple name: how many more the text before has than the one after.
    std::optional<std::map<std::string_view, std::int64_t>> fewer_;
    std::optional<FileFacts> facts_after_; // of its names `fewer_` has views
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_GONE_LEFT_HPP
