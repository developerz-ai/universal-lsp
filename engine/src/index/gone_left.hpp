// What became of the definitions that a file had before a diff (engine/index/gone.hpp), by what the
// index has of the file. Of a whole text the whole names say it. Of the few lines that the hunks
// have, `open` may be any `open` of the file, unless they show what it was in.
//
// Of several with one name, overloads say, there may be fewer since. Those that the diff leaves
// where they are stay. One that it takes out is gone where the language tells it from all that
// stand still (index/side_by_side.hpp), and else nobody says that it is none of those.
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
#include <utility>
#include <vector>

namespace ulsp::indexer {

enum class Fate : std::uint8_t {
    stays,
    moved, // it is in the file that the diff renames this one to, and who names it by its file
           // fails
    gone,
    unclear, // the file has one of the name, which may be this one, another, or an overload of it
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
    /// By which it is looked for: the whole name in a whole text, else the simple one.
    std::string_view name_in(const FileFacts& facts, std::uint32_t def) const;
    bool goes(std::uint32_t def) const;
    bool of_its_owner(std::uint32_t def, std::uint32_t other) const;
    Fate beside(std::uint32_t def, const std::vector<std::uint32_t>& standing) const;
    bool put_back(std::uint32_t def);
    bool back_in_its_owner(std::uint32_t def) const;

    const FileFacts& before_;
    const EarlierText& text_;
    const FileFacts* held_; // `left`, or else `now`
    Fate held_is_ = Fate::stays;
    std::function<std::optional<FileFacts>()> after_;
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> called_; // in `held_`
    /// By name_in(): how many more the text before has than the one after.
    std::optional<std::map<std::string_view, std::int64_t>> fewer_;
    /// The same of a few lines by owner_in() too.
    std::map<std::pair<std::string_view, std::string_view>, std::int64_t> fewer_in_;
    std::optional<FileFacts> facts_after_; // of its names those two have views
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_GONE_LEFT_HPP
