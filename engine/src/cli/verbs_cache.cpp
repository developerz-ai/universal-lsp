// `ulsp cache ls|prune` and the CLI's automatic sweep (docs/engine/cli.md,
// "Cache"). Neither names a workspace, so both sit outside the verb table and
// its Session; the policy itself is engine/cache/sweep.hpp.
#include "cli/verbs.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/rpc/json.hpp"

#include <array>
#include <cstdio>
#include <ostream>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;
using std::chrono::seconds;

const FlagSpec json_flag{"--json", false, "print the {status, summary, data, next} envelope"};

const std::array<VerbSpec, 2>& specs() {
    static const std::array<VerbSpec, 2> table{{
        {"ls", "", "every workspace cache: root, size, last use, state", {json_flag}, 0, 0},
        {"prune",
         "",
         "delete caches unused past the TTL, or whose workspace is gone or replaced; exit 1 when "
         "one that should go was left",
         {json_flag,
          {"--older-than", true, "the TTL for this run: 7d, 12h, ... (default ULSP_CACHE_TTL)"},
          {"--dry-run", false, "say what would go; delete nothing"}},
         0,
         0},
    }};
    return table;
}

std::string size_text(std::uint64_t bytes) {
    constexpr std::array<const char*, 4> units{"B", "KiB", "MiB", "GiB"};
    auto value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < units.size()) {
        value /= 1024.0;
        ++unit;
    }
    std::array<char, 32> out{};
    std::snprintf(out.data(), out.size(), unit == 0 ? "%.0f %s" : "%.1f %s", value, units[unit]);
    return out.data();
}

std::string age_text(const cache::CacheEntry& e, cache::WallTime now) {
    if (!e.last_used) {
        return "never";
    }
    return cache::short_duration(std::chrono::duration_cast<seconds>(now - *e.last_used)) + " ago";
}

std::int64_t unix_seconds(const std::optional<cache::WallTime>& t) {
    return t ? std::chrono::duration_cast<seconds>(t->time_since_epoch()).count() : 0;
}

bool left_behind(const cache::CacheEntry& e) {
    return e.state == cache::CacheState::in_use || e.state == cache::CacheState::skipped;
}

struct Reply {
    Exit exit = Exit::ok;
    std::string summary;
    std::string text;
};

Exit emit(const CliEnv& env, bool json, const Reply& reply, rpc::MutDoc& doc, rpc::MutVal data) {
    if (json) {
        const auto obj = doc.object();
        doc.set(obj, "status", doc.string(status_name(reply.exit)));
        doc.set(obj, "summary", doc.string(reply.summary));
        doc.set(obj, "data", data);
        doc.set(obj, "next", doc.array());
        env.out << doc.write(obj) << '\n';
    } else {
        env.out << reply.text << reply.summary << '\n';
    }
    return reply.exit;
}

rpc::MutVal entries_json(rpc::MutDoc& doc, const cache::SweepReport& report) {
    const auto caches = doc.array();
    for (const auto& e : report.entries) {
        const auto item = doc.object();
        doc.set(item, "dir", doc.string(e.dir.string()));
        doc.set(item, "root", doc.string(e.root));
        doc.set(item, "bytes", doc.integer(static_cast<std::int64_t>(e.bytes)));
        doc.set(item, "last_used", doc.integer(unix_seconds(e.last_used)));
        doc.set(item, "state", doc.string(cache::to_string(e.state)));
        doc.set(item, "reason", doc.string(e.reason));
        doc.set(item, "removed", doc.boolean(e.removed));
        doc.push(caches, item);
    }
    return caches;
}

void warn(const CliEnv& env, const cache::SweepReport& report) {
    for (const auto& w : report.warnings) {
        env.err << "ulsp: warning: " << w << '\n';
    }
}

Exit cache_ls(const CliEnv& env, const Parsed& parsed, const fs::path& base, seconds ttl) {
    cache::SweepPolicy policy;
    policy.ttl = ttl;
    policy.now = env.clock.wall_now();
    policy.dry_run = true;
    const auto report = cache::sweep(base, policy);
    warn(env, report);
    Reply reply;
    std::uint64_t total = 0;
    for (const auto& e : report.entries) {
        total += e.bytes;
        reply.text += e.dir.filename().string() + "  " + std::string(cache::to_string(e.state)) +
                      "  " + size_text(e.bytes) + "  " + age_text(e, policy.now) + "  " +
                      (e.root.empty() ? "-" : e.root) + '\n';
    }
    reply.summary = report.entries.empty()
                        ? "no caches under " + base.string()
                        : std::to_string(report.entries.size()) + " caches, " + size_text(total) +
                              " (TTL " +
                              (ttl == seconds{0} ? "never" : cache::short_duration(ttl)) + ")";
    rpc::MutDoc doc;
    const auto data = doc.object();
    doc.set(data, "base", doc.string(base.string()));
    doc.set(data, "ttl_seconds", doc.integer(ttl.count()));
    doc.set(data, "caches", entries_json(doc, report));
    return emit(env, parsed.has("--json"), reply, doc, data);
}

Exit cache_prune(const CliEnv& env, const Parsed& parsed, const fs::path& base, seconds ttl) {
    cache::SweepPolicy policy;
    policy.ttl = ttl;
    if (const auto older = parsed.value("--older-than")) {
        try {
            policy.ttl = cache::parse_ttl(*older, "--older-than");
        } catch (const core::ConfigError& e) {
            throw UsageError(e.problem(), e.fix());
        }
    }
    policy.now = env.clock.wall_now();
    policy.dry_run = parsed.has("--dry-run");
    const auto report = cache::sweep(base, policy);
    warn(env, report);
    Reply reply;
    const std::string verb = policy.dry_run ? "would remove" : "removed";
    for (const auto& e : report.entries) {
        if (e.state == cache::CacheState::fresh) {
            continue;
        }
        const bool gone = e.removed || (policy.dry_run && !left_behind(e));
        reply.text += (gone ? verb : std::string("kept")) + "  " + e.dir.filename().string() +
                      "  " + size_text(e.bytes) + "  " + std::string(cache::to_string(e.state)) +
                      ": " + e.reason + '\n';
        if (left_behind(e) || (!gone && !policy.dry_run)) {
            reply.exit = Exit::verdict_false;
        }
    }
    reply.summary = verb + " " + std::to_string(report.removed) + " caches, " +
                    size_text(report.freed) + (policy.dry_run ? "" : " freed");
    rpc::MutDoc doc;
    const auto data = doc.object();
    doc.set(data, "base", doc.string(base.string()));
    doc.set(data, "ttl_seconds", doc.integer(policy.ttl.count()));
    doc.set(data, "dry_run", doc.boolean(policy.dry_run));
    doc.set(data, "removed", doc.integer(static_cast<std::int64_t>(report.removed)));
    doc.set(data, "freed_bytes", doc.integer(static_cast<std::int64_t>(report.freed)));
    doc.set(data, "caches", entries_json(doc, report));
    return emit(env, parsed.has("--json"), reply, doc, data);
}

} // namespace

Exit run_cache(std::span<const std::string_view> args, const CliEnv& env, seconds ttl) {
    const auto parsed = parse_args(args, specs());
    if (!parsed) {
        throw UsageError(std::string(parsed.error().problem()), "see `ulsp cache ls|prune`");
    }
    const fs::path base = cache::cache_base(env.cache);
    return parsed.value().verb->name == "ls" ? cache_ls(env, parsed.value(), base, ttl)
                                             : cache_prune(env, parsed.value(), base, ttl);
}

void sweep_when_due(const CliEnv& env, seconds ttl) {
    try {
        cache::SweepPolicy policy;
        policy.ttl = ttl;
        policy.now = env.clock.wall_now();
        if (const auto report = cache::sweep_if_due(cache::cache_base(env.cache), policy)) {
            warn(env, *report);
        }
    } catch (const core::Error& e) {
        env.err << "ulsp: warning: the daily cache sweep failed: " << e.what() << '\n';
    }
}

} // namespace ulsp::cli
