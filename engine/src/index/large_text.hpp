// Which names stand in the text of a file that is too large to be indexed, or to be held: it is
// read a block at a time.
#ifndef ULSP_ENGINE_SRC_INDEX_LARGE_TEXT_HPP
#define ULSP_ENGINE_SRC_INDEX_LARGE_TEXT_HPP

#include "index/asked_words.hpp"
#include "index/file_blocks.hpp"
#include "index/parse_budget.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The names that a text writes of which one piece after the other is given.
class NamesInPieces {
public:
    /// `asked` is of `names`. Both outlive this.
    NamesInPieces(const AskedWords& asked, std::span<const std::string_view> names)
        : asked_(asked), names_(names), found_(names.size(), false) {
        for (const auto name : names) {
            longest_ = std::max(longest_, name.size());
        }
    }

    /// `last`: the text ends behind it, and else a name that ends there may go on. False when the
    /// time was up first (AskedWords::in).
    bool add(std::string_view piece, bool last) {
        held_.append(piece);
        const std::string_view text = held_;
        const bool whole = asked_.in(text, [&](std::size_t name, std::uint32_t at) {
            const auto end = at + names_[name].size();
            if ((at != 0 || from_the_top_) && (end != text.size() || last)) {
                found_[name] = true;
            }
        });
        // A name that the next piece ends, and the byte before it, which may be one of a longer.
        const auto past = held_.size() - std::min(held_.size(), longest_ + 1);
        from_the_top_ = from_the_top_ && past == 0;
        held_.erase(0, past);
        return whole;
    }

    /// The next piece is the beginning of a text.
    void begin_anew() {
        held_.clear();
        from_the_top_ = true;
    }

    /// In the order of the names.
    std::vector<std::string_view> written() const {
        std::vector<std::string_view> out;
        for (std::size_t name = 0; name < names_.size(); ++name) {
            if (found_[name]) {
                out.push_back(names_[name]);
            }
        }
        return out;
    }

private:
    const AskedWords& asked_;
    std::span<const std::string_view> names_;
    std::vector<bool> found_; // by name
    std::size_t longest_ = 0;
    std::string held_; // the end of what was given
    bool from_the_top_ = true;
};

/// Gives `names` the text of the file at `relative` below `root`. False: not all of it, for it is
/// too large, cannot be read, is written meanwhile, or `go_on`, asked before each block, said so.
template <class GoOn>
bool read_in_blocks(const std::filesystem::path& root, const std::filesystem::path& relative,
                    NamesInPieces& names, const GoOn& go_on) {
    FileBlocks file(root, relative);
    const auto before = file.stamp();
    if (!before || before->size > kMostSearched) {
        return false;
    }
    std::string block(std::size_t{256} << 10, '\0');
    std::uint64_t read = 0;
    while (read < before->size) {
        const auto got = go_on() ? file.next(block) : std::nullopt;
        if (!got || *got == 0) {
            return false;
        }
        read += *got;
        if (!names.add(std::string_view(block).substr(0, *got), read >= before->size)) {
            return false;
        }
    }
    return read == before->size && file.stamp() == before;
}

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_LARGE_TEXT_HPP
