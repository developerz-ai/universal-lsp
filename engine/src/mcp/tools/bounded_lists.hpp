// What an answer says of many files. A frame is cut at its cap (render::enforce_cap), and what is
// cut is lost: so a list ends with how many more there are, and so does a diff.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_BOUNDED_LISTS_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_BOUNDED_LISTS_HPP

#include "engine/core/count.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::mcp::detail {

constexpr std::size_t most_listed = 30;

/// `line(i)` of the first `most` of `count`, and the number of the others, with `more` that nobody
/// has the line of.
template <class Line>
std::string first_of(std::size_t count, const Line& line, std::size_t most = most_listed,
                     std::size_t more = 0) {
    std::string out;
    for (std::size_t i = 0; i < std::min(count, most); ++i) {
        out += line(i);
    }
    more += count > most ? count - most : 0;
    return more != 0 ? out + "- +" + std::to_string(more) + " more\n" : out;
}

/// The diffs of many files: whole ones while there is room, then names, then a number.
class BoundedDiff {
public:
    explicit BoundedDiff(std::size_t room) : room_(room) {}

    void add(std::string_view path, const std::string& diff, std::size_t edits) {
        if (files_ == 0 && diffs_.size() + diff.size() <= room_) {
            diffs_ += diff;
            return;
        }
        edits_ += edits;
        if (++files_ <= most_listed) {
            names_ += "- " + std::string(path) + "  " + core::counted(edits, "edit") + "\n";
        }
    }

    std::string text() const {
        if (files_ == 0) {
            return diffs_;
        }
        return diffs_ + "\nnot shown, for want of room: " + core::counted(edits_, "edit") + " in " +
               core::counted(files_, "file") + "\n" + names_ +
               (files_ > most_listed ? "- +" + std::to_string(files_ - most_listed) + " more\n"
                                     : "");
    }

private:
    std::size_t room_;
    std::string diffs_;
    std::string names_;
    std::size_t files_ = 0; // not shown, with their edits
    std::size_t edits_ = 0;
};

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_BOUNDED_LISTS_HPP
