// What owned_file.cpp and the OwnedDir sources share. Private to engine/src/core.
#ifndef ULSP_ENGINE_SRC_CORE_OWNED_READ_HPP
#define ULSP_ENGINE_SRC_CORE_OWNED_READ_HPP

#include "engine/core/owned_file.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::core::detail {

#if defined(_WIN32)
using NativeFile = void*; // a HANDLE
#else
using NativeFile = int;
#endif

/// At most `max_bytes` of the file `file` is open on, from where `part` says;
/// nullopt unless it is a regular file itself (not a FIFO, a device, a directory
/// or a reparse point).
std::optional<std::string> read_open(NativeFile file, std::size_t max_bytes, Part part);

/// A name nobody else has for staging a replacement of `name` beside it.
std::string staged_name(std::string_view name);

/// Whether `name` is one entry of a directory: not empty, not "." or "..", and
/// with no separator or NUL that would reach past it.
bool child_name(std::string_view name) noexcept;

} // namespace ulsp::core::detail

#endif // ULSP_ENGINE_SRC_CORE_OWNED_READ_HPP
