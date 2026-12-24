#include "line_comments.hpp"

#include "analysis/parse/parent_cache.hpp"

namespace ulsp::analysis::extract::detail {
namespace {

bool may_hold_comment(std::string_view line) {
    return line.find_first_of("#;%") != std::string_view::npos ||
           line.find("//") != std::string_view::npos || line.find("--") != std::string_view::npos;
}

} // namespace

std::uint32_t before_comments(std::string_view source, std::uint32_t at, TSNode root) {
    for (;;) {
        const auto last = source.substr(0, at).find_last_not_of(" \t\r\n");
        if (last == std::string_view::npos ||
            std::string_view(".:>").find(source[last]) == std::string_view::npos ||
            source.substr(last, at - last).find('\n') == std::string_view::npos) {
            return at;
        }
        // Python's `if x:` ends like that too: the tree is asked about a line
        // only when a comment may be in it.
        const auto line = source.substr(0, last);
        if (!may_hold_comment(line.substr(line.rfind('\n') + 1))) {
            return at;
        }
        const auto end = static_cast<std::uint32_t>(last);
        auto node = ts_node_descendant_for_byte_range(root, end, end);
        if (!ts_node_is_extra(node) && !ts_node_eq(node, root)) {
            node = parse::parent_of(node); // the text of Lua's `-- x`, of Rust's `/// x`
        }
        if (!ts_node_is_extra(node) || ts_node_start_byte(node) >= at) {
            return at;
        }
        at = ts_node_start_byte(node);
    }
}

} // namespace ulsp::analysis::extract::detail
