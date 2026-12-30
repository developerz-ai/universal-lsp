#include "engine/session/federation.hpp"

#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/rpc/json.hpp"
#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <sstream>
#include <system_error>
#include <tuple>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

/// nullopt also for one that cannot be read: it publishes no package. Nor does a link: the name is
/// shown, and a repository would have it be that of a file elsewhere.
std::optional<std::string> read_manifest(const fs::path& root, const char* name) {
    std::error_code ec;
    if (const auto size = fs::file_size(root / name, ec); ec || size > workspace::max_index_bytes) {
        return std::nullopt;
    }
    const auto file = core::MappedFile::open_beneath(root, name);
    return file.has_value() ? std::optional(std::string(file.value().view())) : std::nullopt;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

/// `name = "x"` under `[section]` of a TOML file; enough for the one key.
std::optional<std::string> toml_name(const std::string& text, std::string_view section) {
    std::istringstream lines(text);
    std::string raw;
    bool inside = false;
    while (std::getline(lines, raw)) {
        const std::string_view line = trim(raw);
        if (line.starts_with("[")) {
            inside = line == section;
            continue;
        }
        if (!inside || !line.starts_with("name")) {
            continue;
        }
        std::string_view rest = trim(line.substr(4));
        if (!rest.starts_with("=")) {
            continue;
        }
        rest = trim(rest.substr(1));
        if (rest.size() >= 2 && (rest.front() == '"' || rest.front() == '\'') &&
            rest.back() == rest.front()) {
            return std::string(rest.substr(1, rest.size() - 2));
        }
    }
    return std::nullopt;
}

/// A package.json that is not JSON publishes no package (it is the repo's
/// problem, not this query's): a parse failure answers nullopt.
std::optional<rpc::JsonDoc> parse_json(const std::string& text) {
    try {
        return rpc::JsonDoc::parse(text);
    } catch (const core::ProtocolError&) {
        return std::nullopt;
    }
}

std::optional<std::string> json_name(const std::string& text) {
    const auto doc = parse_json(text);
    if (!doc) {
        return std::nullopt;
    }
    const auto name = doc->root().field("name");
    if (name.is_string() && !name.as_string().empty()) {
        return std::string(name.as_string());
    }
    return std::nullopt;
}

std::optional<std::string> go_module(const std::string& text) {
    std::istringstream lines(text);
    std::string raw;
    while (std::getline(lines, raw)) {
        const std::string_view line = trim(raw);
        if (line.starts_with("module ")) {
            return std::string(trim(line.substr(7)));
        }
    }
    return std::nullopt;
}

std::string_view last_segment(std::string_view name) {
    const auto at = name.find_last_of(".:/#\\");
    return at == std::string_view::npos ? name : name.substr(at + 1);
}

} // namespace

std::optional<std::string> package_name(const fs::path& root) {
    if (const auto text = read_manifest(root, "package.json")) {
        if (auto name = json_name(*text)) {
            return name;
        }
    }
    if (const auto text = read_manifest(root, "go.mod")) {
        if (auto name = go_module(*text)) {
            return name;
        }
    }
    if (const auto text = read_manifest(root, "Cargo.toml")) {
        if (auto name = toml_name(*text, "[package]")) {
            return name;
        }
    }
    if (const auto text = read_manifest(root, "pyproject.toml")) {
        if (auto name = toml_name(*text, "[project]")) {
            return name;
        }
    }
    return std::nullopt;
}

std::string moniker(std::string_view package, std::string_view name) {
    return core::one_line(std::string(package)) + "#" + std::string(name);
}

bool imports_package(std::string_view spec, std::string_view package) {
    if (package.empty()) {
        return false;
    }
    std::string crate(package); // Cargo: `my-crate` is imported as `my_crate`
    std::ranges::replace(crate, '-', '_');
    for (const std::string_view p : {package, std::string_view(crate)}) {
        if (spec == p) {
            return true;
        }
        if (spec.starts_with(p)) {
            const std::string_view rest = spec.substr(p.size());
            if (rest.starts_with("/") || rest.starts_with(".") || rest.starts_with("::")) {
                return true;
            }
        }
    }
    return false;
}

std::vector<FederatedUse> uses_of(const indexer::IndexSnapshot& importer, std::string_view package,
                                  std::string_view name, std::size_t limit) {
    const std::string_view wanted = last_segment(name);
    std::vector<FederatedUse> out;
    for (const auto& record : importer.files()) {
        if (record->is_config()) {
            continue;
        }
        const auto& facts = record->extracted->facts();
        std::string spec;
        for (std::size_t i = 0; i < facts.imports.size(); ++i) {
            const std::string_view s = facts.str(facts.imports.spec[i]);
            if (!imports_package(s, package)) {
                continue;
            }
            spec = std::string(s);
            const auto first = facts.imports.first_bound[i];
            for (std::uint32_t b = 0; b < facts.imports.bound_count[i]; ++b) {
                if (facts.str(facts.imports.bound_names[first + b]) == wanted) {
                    out.push_back({record->path, facts.imports.range[i].start_line + 1, spec});
                }
            }
        }
        if (spec.empty()) {
            continue;
        }
        for (std::size_t r = 0; r < facts.refs.size(); ++r) {
            if (facts.str(facts.refs.name[r]) == wanted) {
                out.push_back({record->path, facts.refs.range[r].start_line + 1, spec});
            }
        }
    }
    std::ranges::sort(out, [](const FederatedUse& a, const FederatedUse& b) {
        return std::tie(a.path, a.line) < std::tie(b.path, b.line);
    });
    const auto dup = std::ranges::unique(out, [](const FederatedUse& a, const FederatedUse& b) {
        return a.path == b.path && a.line == b.line;
    });
    out.erase(dup.begin(), dup.end());
    if (out.size() > limit) {
        out.resize(limit);
    }
    return out;
}

FederatedAnswer federated_uses(const WorkspaceRegistry& registry, const WorkspaceHost& own,
                               const std::string& name, const std::stop_token& stop,
                               const std::function<std::chrono::milliseconds()>& left) {
    constexpr std::size_t listed = 50;
    const auto package = package_name(own.root());
    if (!package) {
        return {"federated: " + core::path_text(own.root()) +
                " names no package (package.json, go.mod, Cargo.toml, pyproject.toml)\n"};
    }
    FederatedAnswer out{"used from other workspaces (" + moniker(*package, name) + "):\n"};
    std::size_t found = 0;
    std::size_t silent = 0;
    for (const auto& host : registry.hosts()) {
        if (host.get() == &own || !host->loaded()) {
            continue;
        }
        const auto time = left();
        const Answerable other =
            time.count() == 0 ? Answerable{} : host->prepare_if_loaded({}, stop, time);
        silent += !other.snapshot || other.timed_out ? 1U : 0U;
        if (!other.snapshot) {
            continue;
        }
        for (const FederatedUse& use : uses_of(*other.snapshot, *package, name, listed)) {
            out.text += "- " + core::path_text(host->root()) + "/" + use.path + ":" +
                        std::to_string(use.line) + " (import " + core::one_line(use.spec) + ")\n";
            ++found;
        }
    }
    if (silent != 0) {
        out.complete = false;
        out.text += "(no full answer before the deadline from " + std::to_string(silent) +
                    (silent == 1 ? " workspace" : " workspaces") + ": ask again)\n";
    } else if (found == 0) {
        out.text += "(none in the loaded workspaces)\n";
    }
    return out;
}

} // namespace ulsp::session
