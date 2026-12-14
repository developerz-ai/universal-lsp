#include "engine/install/text_block.hpp"

namespace ulsp::install {
namespace {

std::string remove_hint(std::string_view client) {
    return "ulsp (remove with `ulsp uninstall --client " + std::string(client) + "`)";
}

core::ConfigError block_error(const std::string& problem) {
    return core::ConfigError("install::text_block", problem,
                             "fix the ulsp block by hand (or delete it), then run the command "
                             "again");
}

} // namespace

BlockMarkers toml_markers(std::string_view client) {
    return {"# >>> " + remove_hint(client) + " >>>", "# <<< ulsp <<<"};
}

BlockMarkers markdown_markers(std::string_view client) {
    return {"<!-- >>> " + remove_hint(client) + " >>> -->", "<!-- <<< ulsp <<< -->"};
}

bool has_block(std::string_view text, const BlockMarkers& markers) {
    return text.find(markers.begin) != std::string_view::npos;
}

std::optional<std::string_view> block_text(std::string_view text, const BlockMarkers& markers) {
    const std::size_t begin = text.find(markers.begin);
    if (begin == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t end = text.find(markers.end, begin);
    return end == std::string_view::npos ? text.substr(begin)
                                         : text.substr(begin, end + markers.end.size() - begin);
}

core::Result<std::string> append_block(std::string_view text, const BlockMarkers& markers,
                                       std::string_view body) {
    if (has_block(text, markers)) {
        return core::fail(block_error("a ulsp block is already present"));
    }
    std::string out(text);
    if (!out.empty()) {
        out += out.ends_with('\n') ? "\n" : "\n\n";
    }
    out += markers.begin + "\n";
    out += body;
    if (!body.empty() && !body.ends_with('\n')) {
        out += '\n';
    }
    return out + markers.end + "\n";
}

core::Result<std::string> remove_block(std::string_view text, const BlockMarkers& markers) {
    const std::size_t begin = text.find(markers.begin);
    if (begin == std::string_view::npos) {
        return std::string(text);
    }
    std::size_t end = text.find(markers.end, begin);
    if (end == std::string_view::npos) {
        return core::fail(block_error("the ulsp block has no end marker '" + markers.end + "'"));
    }
    end += markers.end.size();
    if (end < text.size() && text[end] == '\n') {
        ++end;
    }
    // The blank separator line append_block wrote, if there is one.
    std::size_t start = begin;
    if (start >= 2 && text.substr(start - 2, 2) == "\n\n") {
        --start;
    }
    std::string out(text);
    out.erase(start, end - start);
    return out;
}

} // namespace ulsp::install
