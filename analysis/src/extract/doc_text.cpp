#include "analysis/extract/doc_text.hpp"

#include "xml_doc.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>

namespace ulsp::analysis::extract {
namespace {

std::string_view trimmed(std::string_view line) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
}

struct Block {
    std::string_view open;
    std::string_view close;
};

/// The longest that opens first: `/**` before `/*`.
constexpr Block kBlocks[]{
    {"\"\"\"", "\"\"\""}, {"'''", "'''"},  {"/*", "*/"},   {"(*", "*)"},
    {"{-", "-}"},         {"<!--", "-->"}, {"--[[", "]]"}, {"\"", "\""},
};

/// `///` of `/// Says so.`, `--` of `-- | Says so.`: the first line's punctuation.
std::string_view line_mark(std::string_view line) {
    return line.substr(0, std::min(line.find_first_not_of("/#-%;!"), line.size()));
}

} // namespace

std::string doc_text(std::string_view raw) {
    raw = trimmed(raw.substr(std::min(raw.find_first_not_of(" \t\r\n"), raw.size())));
    const auto quote = raw.find_first_of("\"'");
    if (quote != std::string_view::npos && quote <= 2 &&
        std::ranges::all_of(raw.substr(0, quote), [](char c) {
            return c == '~' || std::isalpha(static_cast<unsigned char>(c)) != 0;
        })) {
        raw.remove_prefix(quote); // `r"""`, `~S"""`
    }
    const auto* const block =
        std::ranges::find_if(kBlocks, [&](const Block& b) { return raw.starts_with(b.open); });
    const bool is_block = block != std::end(kBlocks);
    if (is_block) {
        raw.remove_prefix(block->open.size());
        while (raw.ends_with('\n') || raw.ends_with(' ')) {
            raw.remove_suffix(1);
        }
        raw.remove_suffix(raw.ends_with(block->close) ? block->close.size() : 0);
        while (raw.starts_with('*') || raw.starts_with('!')) { // `/**`, `/*!`
            raw.remove_prefix(1);
        }
    }
    const auto mark = is_block ? std::string_view{} : line_mark(raw);
    std::string out;
    while (!raw.empty()) {
        const auto end = raw.find('\n');
        auto line = trimmed(raw.substr(0, end));
        raw.remove_prefix(end == std::string_view::npos ? raw.size() : end + 1);
        if (is_block && block->open == "/*") {                  // ` * says so`
            line.remove_prefix(line.starts_with("/*") ? 2 : 0); // a run of one-line comments
            line.remove_suffix(line.ends_with("*/") ? 2 : 0);
            line.remove_prefix(line.starts_with('*') ? 1 : 0);
        } else if (!mark.empty()) {
            line.remove_prefix(line.starts_with(mark)
                                   ? mark.size()
                                   : std::min(line_mark(line).size(), mark.size()));
        }
        line = trimmed(line);
        line.remove_prefix(line.starts_with("| ") && out.empty() ? 2 : 0); // Haskell's `-- | `
        if (!line.empty() || !out.empty()) {
            out.append(line).push_back('\n');
        }
    }
    while (!out.empty() && out.back() == '\n') {
        out.pop_back();
    }
    return is_xml_doc(out) ? xml_doc_text(out) : out;
}

} // namespace ulsp::analysis::extract
