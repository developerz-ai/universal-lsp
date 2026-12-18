// The shape of each value a crash handler writes, one key at a time.
//
// It checks shape, not provenance: a crash file is the user's own and anybody who
// can write there can write a value of the right shape. What it guarantees is
// narrower and holds for any file: no value carries a path, free text or a
// character its key never has, and `message`, the one free-form field, is never
// read back at all.
#ifndef ULSP_ENGINE_SRC_CRASH_FIELDS_HPP
#define ULSP_ENGINE_SRC_CRASH_FIELDS_HPP

#include <string_view>

namespace ulsp::crash::detail {

/// Whether `value` has the shape a handler writes for `key`; false for an unknown
/// key and for `message`.
bool well_formed(std::string_view key, std::string_view value) noexcept;

} // namespace ulsp::crash::detail

#endif // ULSP_ENGINE_SRC_CRASH_FIELDS_HPP
