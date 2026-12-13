// A marked block appended to a text file (TOML config, markdown instructions)
// and removed again by its markers. The markers name the command that wrote
// the block, so a reader of the file knows how to take it out.
#ifndef ULSP_ENGINE_INSTALL_TEXT_BLOCK_HPP
#define ULSP_ENGINE_INSTALL_TEXT_BLOCK_HPP

#include "engine/core/error.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace ulsp::install {

struct BlockMarkers {
    std::string begin;
    std::string end;
};

/// `# >>> ulsp … >>>` / `# <<< ulsp <<<` for TOML.
BlockMarkers toml_markers(std::string_view client);

/// The same markers inside HTML comments, for markdown.
BlockMarkers markdown_markers(std::string_view client);

/// Appends `body` (newline-terminated) between the markers, after a blank line
/// when the file is not empty. A block already present is an error.
core::Result<std::string> append_block(std::string_view text, const BlockMarkers& markers,
                                       std::string_view body);

/// Removes the block and the blank line `append_block` put before it. Absent is
/// not an error; an unterminated block is.
core::Result<std::string> remove_block(std::string_view text, const BlockMarkers& markers);

/// The block with its markers, to the end of `text` when unterminated; nullopt when absent.
std::optional<std::string_view> block_text(std::string_view text, const BlockMarkers& markers);

bool has_block(std::string_view text, const BlockMarkers& markers);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_TEXT_BLOCK_HPP
