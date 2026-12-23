#include "engine/workspace/left_out.hpp"

namespace ulsp::workspace {

std::size_t LeftOutReport::source() const noexcept {
    std::size_t out = 0;
    for (const LeftOut& row : rows) {
        out += row.source;
    }
    return out;
}

std::string describe(const LeftOut& row) {
    std::string out = row.path + " (" + (row.declared ? ".gitattributes; " : "");
    if (row.tracked == 0) {
        return out + "no file in it is tracked)";
    }
    out +=
        std::to_string(row.tracked) + (row.tracked == 1 ? " tracked file, " : " tracked files, ");
    return out + (row.source == 0 ? "none" : std::to_string(row.source)) + " source)";
}

std::string toml_line(const LeftOut& row) {
    // A literal string where the pattern has an escape of its own to keep.
    const bool literal = row.bring_back.find('\\') != std::string::npos &&
                         row.bring_back.find('\'') == std::string::npos;
    std::string text;
    for (const char c : row.bring_back) {
        if (!literal && (c == '\\' || c == '"')) {
            text += '\\';
        }
        text += c;
    }
    const char quote = literal ? '\'' : '"';
    return "exclude = [" + (quote + text) + quote + "]";
}

} // namespace ulsp::workspace
