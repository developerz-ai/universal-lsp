// What `ulsp doctor` prints, and the rows that are made in a file of their own.
#ifndef ULSP_ENGINE_SRC_CLI_DOCTOR_ROWS_HPP
#define ULSP_ENGINE_SRC_CLI_DOCTOR_ROWS_HPP

#include "cli/session.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::cli {

struct DoctorRow {
    enum class Status : std::uint8_t { ok, warn, fail };

    std::string check;
    Status status = Status::ok;
    std::string detail;
    /// A command to run, or what to change; "" on a row that needs nothing.
    std::string fix;
};

/// The entries that start ulsp: each client's own, and the one the repository shares.
void entry_rows(const Session& s, std::vector<DoctorRow>& rows);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_SRC_CLI_DOCTOR_ROWS_HPP
