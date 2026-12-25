// Private to the update module: does a downloaded ulsp start on this machine?
#ifndef ULSP_ENGINE_SRC_UPDATE_START_CHECK_HPP
#define ULSP_ENGINE_SRC_UPDATE_START_CHECK_HPP

#include "engine/core/error.hpp"
#include "engine/update/release.hpp"

#include <chrono>
#include <filesystem>
#include <variant>

namespace ulsp::update {

/// Runs `<binary> --version` and holds what it prints against `release`. A processor or a
/// system older than a release is built for shows only here: the signature and the sha256
/// say the bytes are ours, not that they run. The process gets an empty stdin, two pipes of
/// ours and no terminal, and is killed after `limit`. An error says how it ended.
core::Result<std::monostate> starts_as(const std::filesystem::path& binary, const Version& release,
                                       std::chrono::milliseconds limit);

/// The same for the binary `ulsp update --rollback` is about to put back: a file ulsp left
/// beside itself, of a version nobody noted. It has to print one.
core::Result<std::monostate> starts(const std::filesystem::path& binary,
                                    std::chrono::milliseconds limit);

} // namespace ulsp::update

#endif // ULSP_ENGINE_SRC_UPDATE_START_CHECK_HPP
