// The shape of each value a crash handler writes, one key at a time.
//
// A request and a source place must be on core/allowlist.hpp's lists; every other
// value is checked for its shape. That is not provenance: a crash file is the
// user's own, and anybody who can write there can write a value that passes. What
// holds for any file: no value carries a path, free text or a character its key
// never has, and `message`, the one free-form field, is never read back at all.
#ifndef ULSP_ENGINE_SRC_CRASH_FIELDS_HPP
#define ULSP_ENGINE_SRC_CRASH_FIELDS_HPP

#include <string_view>

namespace ulsp::crash::detail {

/// Whether `value` has the shape a handler writes for `key`; false for an unknown
/// key and for `message`.
bool well_formed(std::string_view key, std::string_view value) noexcept;

/// Whether `name` is one `crash_file_name` (record.hpp) writes: `crash-`, the
/// seconds, `-`, the pid, `.txt`, each number decimal without a leading zero.
bool is_crash_file_name(std::string_view name) noexcept;

} // namespace ulsp::crash::detail

#endif // ULSP_ENGINE_SRC_CRASH_FIELDS_HPP
