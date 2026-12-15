#ifndef ULSP_INSTALL_OUTDATED_HPP
#define ULSP_INSTALL_OUTDATED_HPP

#include "engine/core/error.hpp"
#include "engine/install/installer.hpp"

#include <filesystem>

namespace ulsp::install {

/// Whether an entry recorded in `dir` is not what `plan` would write over the same
/// original: an earlier ulsp registered another command.
core::Result<bool> is_outdated(const ClientPlan& plan, const std::filesystem::path& dir);

} // namespace ulsp::install

#endif // ULSP_INSTALL_OUTDATED_HPP
