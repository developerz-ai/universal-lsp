// `ulsp cache ls|prune` and the CLI's automatic sweep (docs/engine/cli.md,
// "Cache"). Neither names a workspace, so neither has a Session; the policy itself
// is engine/cache/sweep.hpp.
#include "cli/verbs.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/core/units.hpp"

#include <ostream>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;
using core::size_text;
using std::chrono::seconds;

std::string age_text(const cache::CacheEntry& e, cache::WallTime now) {
    if (!e.last_used) {
        return "never";
    }
    return cache::short_duration(std::chrono::duration_cast<seconds>(now - *e.last_used)) + " ago";
}

/// Whose cache it is: an engine from before 1.0 did not sign the name.
std::string writer(const cache::CacheEntry& e) {
    return "ulsp " + (e.name.engine_version.empty() ? "0.x" : e.name.engine_version);
}

std::int64_t unix_seconds(const std::optional<cache::WallTime>& t) {
    return t ? std::chrono::duration_cast<seconds>(t->time_since_epoch()).count() : 0;
}

bool left_behind(const cache::CacheEntry& e) {
    return e.state == cache::CacheState::in_use || e.state == cache::CacheState::skipped;
}

rpc::MutVal entries_json(rpc::MutDoc& doc, const cache::SweepReport& report) {
    const auto caches = doc.array();
    for (const auto& e : report.entries) {
        const auto item = doc.object();
        doc.set(item, "dir", doc.path(e.dir));
        doc.set(item, "root", doc.string(e.root));
        doc.set(item, "engine_version", doc.string(e.name.engine_version));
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

Answer cache_ls(const CliEnv& env, const fs::path& base, seconds ttl, const Output& out) {
    cache::SweepPolicy policy;
    policy.ttl = ttl;
    policy.now = env.clock.wall_now();
    policy.dry_run = true;
    const auto report = cache::sweep(base, policy);
    warn(env, report);
    Answer reply;
    std::uint64_t total = 0;
    for (const auto& e : report.entries) {
        total += e.bytes;
        reply.text += e.dir.filename().string() + "  " + writer(e) + "  " +
                      std::string(cache::to_string(e.state)) + "  " + size_text(e.bytes) + "  " +
                      age_text(e, policy.now) + "  " + (e.root.empty() ? "-" : e.root) + '\n';
    }
    reply.summary = report.entries.empty()
                        ? "no caches under " + base.string()
                        : std::to_string(report.entries.size()) + " caches, " + size_text(total) +
                              " (TTL " +
                              (ttl == seconds{0} ? "never" : cache::short_duration(ttl)) + ")";
    reply.text += reply.summary + "\n";
    auto& doc = out.doc;
    doc.set(out.data, "base", doc.path(base));
    doc.set(out.data, "ttl_seconds", doc.integer(ttl.count()));
    doc.set(out.data, "bytes", doc.integer(static_cast<std::int64_t>(total)));
    doc.set(out.data, "caches", entries_json(doc, report));
    return reply;
}

Answer cache_prune(const CliEnv& env, const Parsed& parsed, const fs::path& base, seconds ttl,
                   const Output& out) {
    cache::SweepPolicy policy;
    policy.ttl = ttl;
    if (const auto older = parsed.value("--older-than")) {
        policy.ttl = cache::parse_ttl(*older, "--older-than");
    }
    policy.now = env.clock.wall_now();
    policy.dry_run = parsed.has("--dry-run");
    const auto report = cache::sweep(base, policy);
    warn(env, report);
    Answer reply;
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
    reply.text += reply.summary + "\n";
    auto& doc = out.doc;
    doc.set(out.data, "base", doc.path(base));
    doc.set(out.data, "ttl_seconds", doc.integer(policy.ttl.count()));
    doc.set(out.data, "dry_run", doc.boolean(policy.dry_run));
    doc.set(out.data, "removed", doc.integer(static_cast<std::int64_t>(report.removed)));
    doc.set(out.data, "freed_bytes", doc.integer(static_cast<std::int64_t>(report.freed)));
    doc.set(out.data, "caches", entries_json(doc, report));
    return reply;
}

} // namespace

Answer run_cache(const Parsed& parsed, const CliEnv& env, seconds ttl, const Output& out) {
    const fs::path base = cache::cache_base(env.cache);
    return parsed.command->sub == "ls" ? cache_ls(env, base, ttl, out)
                                       : cache_prune(env, parsed, base, ttl, out);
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
