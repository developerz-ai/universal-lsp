// `ulsp doctor` on the configuration files that start ulsp (engine/install).
#include "cli/doctor_rows.hpp"
#include "engine/cli/cli.hpp"
#include "engine/core/shell_word.hpp"

#include <algorithm>
#include <filesystem>
#include <utility>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

using Row = DoctorRow;
using Status = Row::Status;

/// What an edit of `file` that was killed left there: the command that wrote it puts
/// it back, or clears it away.
void leftover(Row& row, const fs::path& left, bool gone, const std::string& fix) {
    if (left.empty()) {
        return;
    }
    row.status = gone ? Status::fail : std::max(row.status, Status::warn);
    row.detail += gone ? " is gone: an interrupted edit left it at " + left.string()
                       : "; an interrupted edit left an earlier configuration at " + left.string();
    row.fix = row.fix.empty() ? fix : row.fix;
}

/// A row for each client that is set up, and one for the others.
void client_rows(const std::vector<ClientSetup>& clients, std::vector<Row>& rows) {
    using State = ClientSetup::State;
    std::string absent;
    for (const ClientSetup& c : clients) {
        Row row{"client " + c.client, Status::ok, c.file.string(), {}};
        switch (c.state) {
        case State::absent:
            if (c.leftover.empty()) {
                absent += (absent.empty() ? "" : ", ") + c.client;
                continue;
            }
            row.detail += " has no ulsp entry";
            break;
        case State::interrupted:
            break;
        case State::current:
            row.detail += " starts ulsp";
            break;
        case State::by_hand:
            row.detail += " has a ulsp entry `ulsp install` did not write";
            break;
        case State::outdated:
            row.status = Status::warn;
            row.detail += " has an entry an earlier version wrote";
            row.fix = "ulsp install --client " + c.client;
            break;
        case State::unreadable:
            row.status = Status::fail;
            row.detail += ": " + c.problem;
            row.fix = "repair the file, then ulsp install --client " + c.client;
            break;
        }
        leftover(row, c.leftover, c.state == State::interrupted,
                 "ulsp install --client " + c.client);
        rows.push_back(std::move(row));
    }
    if (!absent.empty()) {
        rows.push_back({"clients",
                        Status::ok,
                        "not set up: " + absent + " (`ulsp install --client <name>`)",
                        {}});
    }
}

/// The `.mcp.json` a repository shares, when it has one: who the entry in it works for, and
/// whether one of `clients` has another beside it.
void project_row(const Session& s, const std::vector<ClientSetup>& clients,
                 std::vector<Row>& rows) {
    if (!s.env().outside.project) {
        return;
    }
    using State = ProjectEntry::State;
    const ProjectEntry found = s.env().outside.project(s.root());
    for (const ClientSetup& client : clients) {
        if (const auto two = two_entries(client, found)) {
            rows.push_back(
                {"client " + client.client + " here", Status::warn, two->problem, two->advice});
        }
    }
    const std::string fix = "ulsp install --project --root=" + core::shell_word(s.root().string());
    Row row{".mcp.json", Status::ok, found.file.string(), {}};
    const auto worth_changing = [&](const char* detail) {
        row.status = Status::warn;
        row.detail += detail;
        row.fix = fix;
    };
    switch (found.state) {
    case State::no_file:
        return;
    case State::absent:
        row.detail +=
            " has no ulsp entry (`ulsp install --project` adds one for all who work here)";
        break;
    case State::shared:
        row.detail += " starts ulsp, and fetches it for who has none";
        break;
    case State::own:
        row.detail += " has a ulsp entry of its own";
        break;
    case State::needs_ulsp:
        worth_changing(" starts an installed ulsp: it fails for everyone who has none, with no "
                       "word on how to get it");
        break;
    case State::fetches:
        worth_changing(" asks the network for ulsp at each start, also where it is installed");
        break;
    case State::reworded:
        worth_changing(" has an earlier version's ulsp entry");
        break;
    case State::unreadable:
        row.status = Status::warn;
        row.detail += ": " + found.problem;
        row.fix = "repair the file, then " + fix;
        break;
    case State::interrupted:
        break;
    }
    leftover(row, found.leftover, found.state == State::interrupted, fix);
    rows.push_back(std::move(row));
}

} // namespace

void entry_rows(const Session& s, std::vector<Row>& rows) {
    const auto& ask = s.env().outside.clients;
    const auto clients = ask ? ask() : std::vector<ClientSetup>{};
    client_rows(clients, rows);
    project_row(s, clients, rows);
}

} // namespace ulsp::cli
