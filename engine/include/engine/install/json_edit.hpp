// Byte-preserving edits to a user's JSON / JSONC config file: add or remove one
// member of one object, and leave every other byte — comments, key order,
// formatting — exactly as it was. A parse-and-reserialize round trip would
// rewrite a file the user owns; `ulsp uninstall` must be able to give it back.
#ifndef ULSP_ENGINE_INSTALL_JSON_EDIT_HPP
#define ULSP_ENGINE_INSTALL_JSON_EDIT_HPP

#include "engine/core/error.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ulsp::install {

/// The value `install` writes: a flat object of strings, booleans and string
/// arrays. Rendered in the file's own indentation.
struct Field {
    std::string key;
    std::variant<std::string, bool, std::vector<std::string>> value;
};

using FlatObject = std::vector<Field>;

/// A value written verbatim, on one line: already valid JSON (the Claude Code
/// hook entry is an array of objects, which a FlatObject cannot hold).
struct RawJson {
    std::string text;
};

/// A JSON string literal for `text` (quotes included).
std::string json_quote(std::string_view text);

/// Inserts `"name": value` as the last member of the object reached by `path`
/// (keys from the root), creating missing objects along the way. An empty or
/// whitespace-only `text` is treated as `{}`. A member already named `name` is
/// an error, never overwritten.
core::Result<std::string> insert_member(std::string_view text, std::span<const std::string> path,
                                        std::string_view name, const FlatObject& value);

/// The same, for a verbatim value.
core::Result<std::string> insert_member(std::string_view text, std::span<const std::string> path,
                                        std::string_view name, const RawJson& value);

/// The text of member `name`'s value at `path`, byte for byte; nullopt when absent.
core::Result<std::optional<std::string>>
member_value(std::string_view text, std::span<const std::string> path, std::string_view name);

/// sha256 of a JSON value with its key order and whitespace normalized.
std::string value_digest(std::string_view value);

/// Removes member `name` (and its separating comma) from the object at `path`.
/// Absent is not an error: the text comes back unchanged.
core::Result<std::string> remove_member(std::string_view text, std::span<const std::string> path,
                                        std::string_view name);

/// Whether the object at `path` exists and has a member `name`.
core::Result<bool> has_member(std::string_view text, std::span<const std::string> path,
                              std::string_view name);

/// Whether the object at `path` exists and has no members.
core::Result<bool> is_empty_object(std::string_view text, std::span<const std::string> path);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_JSON_EDIT_HPP
