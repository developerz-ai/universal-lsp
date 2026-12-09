// The agent power verbs (plan 101 slices 14 and 21), in-process: check-layers
// (exit 1 on a violation), trace, changes --since a snapshot, sg --rewrite
// (dry run and write, refusing a rewrite that breaks the syntax), sg --rules,
// map --mode unreferenced, and the --git-range refusal.
#include "cli_fixture.hpp"
#include "index/protobuf.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The Windows types must precede the SDDL helpers.
#include <sddl.h>
#else
#include <sys/stat.h>
#endif

#ifdef __linux__
#include <sys/xattr.h>
#endif

namespace ulsp::test {
namespace {

using cli::Exit;
using namespace std::string_view_literals;

constexpr const char* kLayers = "[layers.app]\n"
                                "paths = [\"src/main.ts\"]\n"
                                "may_use = [\"util\"]\n"
                                "[layers.util]\n"
                                "paths = [\"src/log.ts\", \"src/config.ts\"]\n";

class CliAgent : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }
};

TEST_F(CliAgent, CheckLayersIsAGate) {
    const auto none = run({"check-layers"});
    EXPECT_EQ(none.exit, Exit::usage) << "no rules declared is a mistake, not a pass";
    EXPECT_NE(none.err.find("[layers.<name>]"), std::string::npos) << none.err;

    spit(repo() / "ulsp.toml", kLayers);
    // A gate answers from a synced index only (ulsp.toml is itself indexed).
    EXPECT_EQ(run({"check-layers"}).exit, Exit::unusable);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"check-layers"});
    EXPECT_EQ(r.exit, Exit::verdict_false);
    expect_golden("check_layers.txt", r.out);
    const auto json = run({"check-layers", "--json"}).json();
    EXPECT_EQ(json.root().require("data").require("violations").elements().size(), 2U);

    spit(repo() / "ulsp.toml", std::string(kLayers) + "may_use = [\"app\"]\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(run({"check-layers"}).exit, Exit::ok);
}

TEST_F(CliAgent, TraceReadsStdinOrAFile) {
    const std::string trace = "TypeError: boom\n"
                              "    at parseConfig (/ci/repo/src/config.ts:3:10)\n"
                              "    at main (/ci/repo/src/main.ts:5:18)\n";
    const auto r = run({"trace"}, trace);
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    expect_golden("trace.txt", r.out);
    spit(scratch_.path() / "crash.txt", trace);
    EXPECT_EQ(run({"trace", (scratch_.path() / "crash.txt").string()}).out, r.out);
    EXPECT_EQ(run({"trace"}, "nothing to see\n").exit, Exit::verdict_false);
}

TEST_F(CliAgent, ChangesSinceASnapshot) {
    const auto base = scratch_.path() / "base";
    ASSERT_EQ(run({"index", "snapshot", base.string()}).exit, Exit::ok);
    spit(repo() / "pkg/store.py", "class Store:\n    def get(self, key, default=None):\n"
                                  "        return key\n\n\n"
                                  "def open_store():\n    return Store()\n\n\n"
                                  "def close_store():\n    return None\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"changes", "--since", base.string()});
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    // The class body holds the method: it changed too.
    EXPECT_NE(r.out.find("body  class Store (pkg/store.py:1)"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("signature  method Store.get (pkg/store.py:2)"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("added  function close_store (pkg/store.py:10)"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("added  variable Store.get.default (pkg/store.py:2)"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("summary: 4 definitions changed since"), std::string::npos) << r.out;
    EXPECT_EQ(run({"changes"}).exit, Exit::usage);
    EXPECT_EQ(run({"changes", "--since", (scratch_.path() / "nope").string()}).exit,
              Exit::unusable);
}

TEST_F(CliAgent, SgRewriteDryRunThenWrite) {
    const std::string before = slurp(repo() / "src/main.ts");
    const auto dry = run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite",
                          "parseConfig($X, true)", "--dry-run"});
    EXPECT_EQ(dry.exit, Exit::ok) << dry.err;
    expect_golden("sg_rewrite_dry_run.txt", dry.out);
    EXPECT_EQ(slurp(repo() / "src/main.ts"), before) << "a dry run writes nothing";

    const std::string test_before = slurp(repo() / "test/config.test.ts");
    EXPECT_EQ(test_before.find(", true)"), std::string::npos) << "a dry run writes nothing";
    EXPECT_EQ(
        run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite", "x", "--limit", "1"})
            .exit,
        Exit::usage)
        << "a rewrite is never silently partial";
    EXPECT_EQ(
        run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite", "x", ".", "/"}).exit,
        Exit::usage);
    EXPECT_EQ(slurp(repo() / "src/main.ts"), before);
    spit(repo() / "src-old/a.ts", "parseConfig(\"q\");\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto wrote = run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite",
                            "parseConfig($X, true)", "src"});
    EXPECT_EQ(wrote.exit, Exit::ok) << wrote.err;
    EXPECT_NE(slurp(repo() / "src/main.ts").find("parseConfig(\"ulsp.toml\", true)"),
              std::string::npos);
    EXPECT_EQ(slurp(repo() / "test/config.test.ts"), test_before) << "outside the path prefix";
    EXPECT_EQ(slurp(repo() / "src-old/a.ts"), "parseConfig(\"q\");\n") << "`src` is not `src-old`";
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);

    const std::string main_before = slurp(repo() / "src/main.ts");
    const auto broken = run({"sg", "log($X)", "--lang", "typescript", "--rewrite", "log($X"});
    EXPECT_EQ(broken.exit, Exit::verdict_false);
    EXPECT_NE(broken.out.find("refused: src/main.ts"), std::string::npos) << broken.out;
    EXPECT_EQ(slurp(repo() / "src/main.ts"), main_before) << "a refused rewrite writes nothing";
    EXPECT_EQ(run({"sg", "log($X)", "--lang", "typescript", "--rewrite", "log($Y)"}).exit,
              Exit::usage);
    EXPECT_EQ(run({"sg", "log($X)", "--lang", "typescript", "--dry-run"}).exit, Exit::usage);
}

TEST_F(CliAgent, SgRulesIsALintGate) {
    spit(scratch_.path() / "rules.toml", "[rule.no-console]\n"
                                         "lang = \"typescript\"\n"
                                         "pattern = \"console.log($X)\"\n"
                                         "message = \"use the logger\"\n"
                                         "[rule.no-eq-none]\n"
                                         "lang = \"python\"\n"
                                         "pattern = \"$A == None\"\n");
    const auto r = run({"sg", "--rules", (scratch_.path() / "rules.toml").string()});
    EXPECT_EQ(r.exit, Exit::verdict_false);
    expect_golden("sg_rules.txt", r.out);
    // A file the index has not seen yet would be skipped: a stale index refuses.
    spit(repo() / "src/late.ts", "console.log(1);\n");
    EXPECT_EQ(run({"sg", "--rules", (scratch_.path() / "rules.toml").string()}).exit,
              Exit::unusable);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto fresh = run({"sg", "--rules", (scratch_.path() / "rules.toml").string()});
    EXPECT_NE(fresh.out.find("src/late.ts:1: no-console"), std::string::npos) << fresh.out;
    // A scope written `./src` is the workspace's `src`.
    spit(scratch_.path() / "scoped.toml", "[rule.no-console]\nlang = \"typescript\"\n"
                                          "pattern = \"console.log($X)\"\npaths = [\"./src\"]\n");
    const auto scoped = run({"sg", "--rules", (scratch_.path() / "scoped.toml").string()});
    EXPECT_EQ(scoped.exit, Exit::verdict_false) << scoped.out;
    EXPECT_NE(scoped.out.find("src/late.ts:1: no-console"), std::string::npos) << scoped.out;
    spit(scratch_.path() / "root.toml", "[rule.no-console]\nlang = \"typescript\"\n"
                                        "pattern = \"console.log($X)\"\npaths = [\"/\"]\n");
    EXPECT_EQ(run({"sg", "--rules", (scratch_.path() / "root.toml").string()}).exit, Exit::usage)
        << "an absolute scope is a mistake, never the whole workspace";
    spit(scratch_.path() / "mixed.toml", "[rule.no-console]\nlang = \"typescript\"\n"
                                         "pattern = \"console.log($X)\"\npaths = [\".\", \"/\"]\n");
    EXPECT_EQ(run({"sg", "--rules", (scratch_.path() / "mixed.toml").string()}).exit, Exit::usage);
    spit(scratch_.path() / "parent.toml", "[rule.no-console]\nlang = \"typescript\"\n"
                                          "pattern = \"console.log($X)\"\npaths = [\"../src\"]\n");
    EXPECT_EQ(run({"sg", "--rules", (scratch_.path() / "parent.toml").string()}).exit, Exit::usage);
    spit(scratch_.path() / "bad.toml",
         "[rule.x]\nlang = \"python\"\npattern = \"a\"\nfix = \"b\"\n");
    const auto bad = run({"sg", "--rules", (scratch_.path() / "bad.toml").string()});
    EXPECT_EQ(bad.exit, Exit::usage);
    EXPECT_NE(bad.err.find("unknown or mistyped key 'rule.x.fix'"), std::string::npos) << bad.err;
}

TEST_F(CliAgent, MapUnreferencedAndGitRangeRefusal) {
    spit(repo() / "pkg/unused.py", "def helper():\n    return 1\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"map", "--mode", "unreferenced"});
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_NE(r.out.find("- function helper (pkg/unused.py:1)"), std::string::npos) << r.out;

    const auto refused = run({"affected", "--git-range", "main..HEAD;rm -rf ~"});
    EXPECT_EQ(refused.exit, Exit::usage);
    EXPECT_NE(refused.err.find("git diff A..B | ulsp affected --diff -"), std::string::npos)
        << refused.err;
    EXPECT_EQ(refused.err.find("rm -rf"), std::string::npos) << "the value is never echoed";
}

TEST_F(CliAgent, ExportEveryFormatAndMeasureAgainstOurOwnScip) {
    const auto out = scratch_.path() / "out";
    // Files beside the output that look like staging names are the user's: never touched.
    spit(out / "sqlite.out.ulsp-new", "sentinel");
    spit(out / "jsonl.out.ulsp-new", "sentinel");
    for (const char* format : {"--jsonl", "--graphml", "--scip", "--sqlite"}) {
        const auto file = out / (std::string(format + 2) + ".out");
        const auto r = run({"export", format, file.string()});
        EXPECT_EQ(r.exit, Exit::ok) << format << r.err;
        EXPECT_FALSE(slurp(file).empty()) << format;
    }
    const auto stdout_jsonl = run({"export", "--jsonl", "-"});
    EXPECT_EQ(stdout_jsonl.out, slurp(out / "jsonl.out"));
    EXPECT_EQ(run({"export", "--jsonl", "--scip", "x"}).exit, Exit::usage);
    EXPECT_EQ(run({"export", "--sqlite", "-"}).exit, Exit::usage);
    EXPECT_TRUE(slurp(out / "sqlite.out").starts_with(std::string("SQLite format 3\0", 16)));
    EXPECT_EQ(slurp(out / "sqlite.out.ulsp-new"), "sentinel");
    EXPECT_EQ(slurp(out / "jsonl.out.ulsp-new"), "sentinel");
    const auto entries = std::distance(fs::directory_iterator(out), fs::directory_iterator{});
    EXPECT_EQ(entries, 6) << "four exports, two sentinels: no staging left behind";

#ifndef _WIN32
    // A requested re-export leaves the existing private file in place.
    fs::permissions(out / "jsonl.out", fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_NE(run({"export", "--jsonl", (out / "jsonl.out").string()}).exit, Exit::ok);
    EXPECT_EQ(fs::status(out / "jsonl.out").permissions() & fs::perms::all,
              fs::perms::owner_read | fs::perms::owner_write);
#endif
    // An existing database may be open: a SQLite export never replaces one.
    const std::string db = slurp(out / "sqlite.out");
    const auto again = run({"export", "--sqlite", (out / "sqlite.out").string()});
    EXPECT_NE(again.exit, Exit::ok);
    EXPECT_NE(again.err.find("already exists"), std::string::npos) << again.err;
    EXPECT_EQ(slurp(out / "sqlite.out"), db);

    const auto cmp = run({"import", "--scip", (out / "scip.out").string()});
    EXPECT_EQ(cmp.exit, Exit::ok) << cmp.err;
    EXPECT_NE(cmp.out.find("missing from our graph: 0"), std::string::npos) << cmp.out;
    EXPECT_NE(cmp.out.find("source-verified, 0 positional only"), std::string::npos) << cmp.out;
    spit(out / "junk.scip", "\x12\x7f");
    EXPECT_EQ(run({"import", "--scip", (out / "junk.scip").string()}).exit, Exit::usage);
}

TEST_F(CliAgent, ImportReportsPositionalDefinitionsSeparately) {
    spit(repo() / "positional.ts", "export function positional() {}\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    indexer::proto::Writer occurrence;
    occurrence.packed(1, {0, 16, 26});
    occurrence.bytes(2, "scip-typescript npm sample 1 positional().");
    occurrence.varint(3, 1); // definition
    indexer::proto::Writer document;
    document.bytes(1, "positional.ts");
    document.bytes(2, occurrence.data());
    document.varint(6, 1); // no embedded source text
    indexer::proto::Writer index;
    index.bytes(2, document.data());
    const auto input = scratch_.path() / "positional.scip";
    spit(input, index.data());

    const auto text = run({"import", "--scip", input.string()});
    ASSERT_EQ(text.exit, Exit::ok) << text.err;
    EXPECT_NE(text.out.find("source-verified, 1 positional only"), std::string::npos) << text.out;
    const auto encoded = run({"import", "--scip", input.string(), "--json"});
    ASSERT_EQ(encoded.exit, Exit::ok) << encoded.err;
    const auto json = encoded.json();
    EXPECT_EQ(json.root().require("data").require("definitions_positional").as_int(), 1);
}

TEST_F(CliAgent, ExportKeepsAnExistingDestination) {
    const auto dest = scratch_.path() / "graph.jsonl";
    spit(dest, "original");
    const auto result = run({"export", "--jsonl", dest.string()});
    EXPECT_NE(result.exit, Exit::ok);
    EXPECT_EQ(slurp(dest), "original");
}

#if defined(_WIN32)
TEST_F(CliAgent, ExportDoesNotReplaceTheExistingWindowsDacl) {
    const auto dest = scratch_.path() / "graph.jsonl";
    spit(dest, "original");
    constexpr SECURITY_INFORMATION dacl = DACL_SECURITY_INFORMATION;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    ASSERT_NE(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                  L"D:P(A;;GA;;;OW)(A;;GR;;;WD)", SDDL_REVISION_1, &descriptor, nullptr),
              FALSE);
    const auto configured =
        ::SetFileSecurityW(dest.c_str(), dacl | PROTECTED_DACL_SECURITY_INFORMATION, descriptor);
    ::LocalFree(descriptor);
    ASSERT_NE(configured, FALSE);

    const auto read_acl = [&] {
        DWORD size = 0;
        (void)::GetFileSecurityW(dest.c_str(), dacl, nullptr, 0, &size);
        std::vector<std::byte> bytes(size);
        wchar_t* encoded = nullptr;
        if (bytes.empty() || !::GetFileSecurityW(dest.c_str(), dacl, bytes.data(), size, &size) ||
            !::ConvertSecurityDescriptorToStringSecurityDescriptorW(bytes.data(), SDDL_REVISION_1,
                                                                    dacl, &encoded, nullptr)) {
            return std::wstring{};
        }
        std::wstring text(encoded);
        ::LocalFree(encoded);
        return text;
    };
    const auto original = read_acl();
    ASSERT_FALSE(original.empty());
    const auto result = run({"export", "--jsonl", dest.string()});
    EXPECT_NE(result.exit, Exit::ok);
    EXPECT_EQ(read_acl(), original);
    EXPECT_EQ(slurp(dest), "original");
}
#else
TEST_F(CliAgent, ExportLeavesAnExistingPipeInPlace) {
    const auto dest = scratch_.path() / "graph.jsonl";
    ASSERT_EQ(::mkfifo(dest.c_str(), 0600), 0);
    const auto result = run({"export", "--jsonl", dest.string()});
    EXPECT_NE(result.exit, Exit::ok);
    EXPECT_TRUE(fs::is_fifo(fs::symlink_status(dest)));
}

TEST_F(CliAgent, InvalidGraphMlFilenameLeavesAnExistingExportUntouched) {
    spit(repo() / "src/invalid-\xEF\xBF\xBE.ts", "export function other() {}\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto out = scratch_.path() / "graph.xml";
    spit(out, "previous export");
    const auto r = run({"export", "--graphml", out.string()});
    EXPECT_NE(r.exit, Exit::ok);
    EXPECT_NE(r.err.find("XML 1.0"), std::string::npos) << r.err;
    EXPECT_EQ(slurp(out), "previous export");
    const auto stdout_result = run({"export", "--graphml", "-"});
    EXPECT_NE(stdout_result.exit, Exit::ok);
    EXPECT_TRUE(stdout_result.out.empty()) << stdout_result.out;
}
#endif

TEST_F(CliAgent, DirectoryInputFailsAndAnEmptyFileSucceeds) {
    const auto dir = scratch_.path();
    const auto r = run({"ingest-cochange", dir.string()});
    EXPECT_EQ(r.exit, Exit::usage) << r.err;
    EXPECT_NE(r.err.find("cannot read"), std::string::npos) << r.err;
    const auto empty = dir / "empty.log";
    spit(empty, "");
    EXPECT_EQ(run({"ingest-cochange", empty.string()}).exit, Exit::verdict_false);
}

TEST_F(CliAgent, ExportSqliteRefusesExistingSidecars) {
    const auto db = scratch_.path() / "graph.db";
    for (const char* suffix : {"-journal", "-wal", "-shm"}) {
        const fs::path sidecar = db.string() + suffix;
        spit(sidecar, "existing SQLite sidecar");
        const auto result = run({"export", "--sqlite", db.string()});
        EXPECT_NE(result.exit, Exit::ok) << result.err;
        EXPECT_NE(result.err.find(sidecar.string()), std::string::npos) << result.err;
        EXPECT_FALSE(fs::exists(db));
        EXPECT_EQ(slurp(sidecar), "existing SQLite sidecar");
        fs::remove(sidecar);
    }
}

#ifdef __linux__
TEST_F(CliAgent, ExportRefusesAGroupWritableNonStickyDirectory) {
    const auto dir = scratch_.path() / "shared";
    fs::permissions(scratch_.path(), fs::perms::others_exec, fs::perm_options::add);
    fs::create_directory(dir);
    fs::permissions(dir, fs::perms::group_write, fs::perm_options::add);
    const auto out = dir / "graph.jsonl";
    const auto result = run({"export", "--jsonl", out.string()});
    EXPECT_NE(result.exit, Exit::ok);
    EXPECT_NE(result.err.find("staging parent"), std::string::npos) << result.err;
    EXPECT_TRUE(fs::is_empty(dir));
}

TEST_F(CliAgent, ExportRefusesToReplaceAnAccessControlledFile) {
    const auto dest = scratch_.path() / "graph.jsonl";
    spit(dest, "original");
    // Owner rw, named user r, owning group none, mask r, other none.
    const unsigned char acl[] = {
        2, 0,   0,   0,   1,   0,   6,  0, 255, 255, 255, 255, 2,   0,   4,
        0, 254, 255, 255, 255, 4,   0,  0, 0,   255, 255, 255, 255, 16,  0,
        4, 0,   255, 255, 255, 255, 32, 0, 0,   0,   255, 255, 255, 255,
    };
    ASSERT_EQ(::setxattr(dest.c_str(), "system.posix_acl_access", acl, sizeof(acl), 0), 0);
    const auto result = run({"export", "--jsonl", dest.string()});
    EXPECT_NE(result.exit, Exit::ok);
    EXPECT_NE(result.err.find("already exists"), std::string::npos) << result.err;
    EXPECT_EQ(slurp(dest), "original");
    EXPECT_EQ(::getxattr(dest.c_str(), "system.posix_acl_access", nullptr, 0), sizeof(acl));
}
#endif

TEST_F(CliAgent, IngestedHistoryShowsInSymbolAnswers) {
    const auto log =
        run({"ingest-cochange"},
            std::string(
                "\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\npkg/store.py\npkg/service.py\n"
                "\0bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n\npkg/store.py\npkg/service.py\n"sv));
    EXPECT_EQ(log.exit, Exit::ok) << log.err;
    EXPECT_NE(log.out.find("co-change: 2 commits"), std::string::npos) << log.out;
    const auto blame = run({"ingest-blame", "pkg/store.py"},
                           "3333333333333333333333333333333333333333 6 6 1\nauthor Ann\n"
                           "author-time 1765152000\nfilename pkg/store.py\n\tdef open_store():\n");
    EXPECT_EQ(blame.exit, Exit::ok) << blame.err;
    const auto cold = run({"map"});
    ASSERT_EQ(cold.exit, Exit::ok) << cold.err;
    const auto profile = run({"ingest-profile"}, "serve;open_store 9\n");
    EXPECT_EQ(profile.exit, Exit::ok) << profile.err;
    // The map ranks around the profile: the hot definition moves up.
    const auto hot = run({"map"});
    ASSERT_EQ(hot.exit, Exit::ok) << hot.err;
    ASSERT_NE(hot.out.find("open_store"), std::string::npos) << hot.out;
    EXPECT_LT(hot.out.find("open_store"), cold.out.find("open_store")) << cold.out << hot.out;

    const auto r = run({"symbol", "open_store"});
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_NE(r.out.find("  last changed 2025-12-08 by Ann (3333333)\n"), std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("  profile: 9 samples (9 self)\n"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("  changes with: pkg/service.py (2)\n"), std::string::npos) << r.out;
    const auto json = run({"symbol", "open_store", "--json"});
    EXPECT_NE(json.out.find("\"history\":\"last changed 2025-12-08 by Ann (3333333)\\nprofile: 9"),
              std::string::npos)
        << json.out;
    EXPECT_EQ(run({"ingest-profile"}, "nothing 1\n").exit, Exit::verdict_false);
}

TEST_F(CliAgent, BlameRejectsUnsyncedIndexAndOutdatedPorcelain) {
    constexpr std::string_view old = "3333333333333333333333333333333333333333 6 6 1\nauthor Ann\n"
                                     "author-time 1765152000\n\tdef open_store():\n";
    const auto path = repo() / "pkg/store.py";
    spit(path, "# New line\n" + slurp(path));
    const auto stale_index = run({"ingest-blame", "pkg/store.py"}, std::string(old));
    EXPECT_EQ(stale_index.exit, Exit::unusable);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto stale_blame = run({"ingest-blame", "pkg/store.py"}, std::string(old));
    EXPECT_EQ(stale_blame.exit, Exit::unusable);
    EXPECT_NE(stale_blame.err.find("porcelain"), std::string::npos) << stale_blame.err;
}

TEST_F(CliAgent, BlameAcceptsAnAliasOfTheWorkspace) {
    auto alias = scratch_.path() / "alias";
#ifdef _WIN32
    const auto native = repo().wstring();
    std::wstring short_path(GetShortPathNameW(native.c_str(), nullptr, 0), L'\0');
    const auto length =
        GetShortPathNameW(native.c_str(), short_path.data(), static_cast<DWORD>(short_path.size()));
    ASSERT_TRUE(length > 0 && length < short_path.size());
    alias = std::wstring_view(short_path.data(), length);
#else
    fs::create_directory_symlink(repo(), alias);
#endif
    const auto blame = run({"ingest-blame", "pkg/store.py"},
                           "3333333333333333333333333333333333333333 6 6 1\nauthor Ann\n"
                           "author-time 1765152000\n\tdef open_store():\n",
                           alias);
    EXPECT_EQ(blame.exit, Exit::ok) << blame.err;
}

TEST_F(CliAgent, SymbolReadsBlameOnlyForMatchingFiles) {
    const auto store = run({"ingest-blame", "pkg/store.py"},
                           "3333333333333333333333333333333333333333 6 6 1\nauthor Ann\n"
                           "author-time 1765152000\n\tdef open_store():\n");
    ASSERT_EQ(store.exit, Exit::ok) << store.err;
    const auto service = run({"ingest-blame", "pkg/service.py"},
                             "2222222222222222222222222222222222222222 4 4 1\nauthor Bob\n"
                             "author-time 1765152001\n\tdef serve():\n");
    ASSERT_EQ(service.exit, Exit::ok) << service.err;
    bool changed = false;
    for (const auto& entry : fs::directory_iterator(cache_dir() / "history/blame")) {
        if (slurp(entry.path()).find("pkg/service.py") != std::string::npos) {
            spit(entry.path(), "broken row\n");
            changed = true;
        }
    }
    ASSERT_TRUE(changed);
    const auto kept = run({"symbol", "open_store"});
    EXPECT_EQ(kept.exit, Exit::ok) << kept.err;
    EXPECT_NE(kept.out.find("by Ann"), std::string::npos) << kept.out;
    EXPECT_NE(run({"symbol", "serve"}).exit, Exit::ok);
}

TEST_F(CliAgent, CheckDocsAndDocMentions) {
    EXPECT_EQ(run({"check-docs"}).exit, Exit::ok);
    spit(repo() / "docs/api.md", "# API\n\nSee `parseConfig()` and `Store.gone`.\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"check-docs"});
    EXPECT_EQ(r.exit, Exit::verdict_false);
    EXPECT_EQ(r.out, "docs/api.md:3: `Store.gone` names no definition in the index\n"
                     "1 stale code references in the docs\n");
    const auto sym = run({"symbol", "parseConfig"});
    EXPECT_NE(sym.out.find("  docs: docs/api.md:3 (# API)\n"), std::string::npos) << sym.out;
    EXPECT_NE(run({"symbol", "parseConfig", "--json"}).out.find("\"docs\":[\"docs/api.md:3\"]"),
              std::string::npos);
    spit(repo() / "docs/api.md", "# API\n\nSee \\`Store.gone` in this literal example.\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(run({"check-docs"}).exit, Exit::ok);
    // A doc written since the last sync would be unchecked: the gate refuses.
    spit(repo() / "docs/new.md", "`Store.fetch`\n");
    EXPECT_EQ(run({"check-docs"}).exit, Exit::unusable);
}

TEST_F(CliAgent, BenchLeavesTheUsersIndexAlone) {
    const auto before = slurp(cache_dir() / "index.ulix");
    const auto r = run({"bench", "--runs", "1", "--json"});
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    const auto doc = r.json();
    EXPECT_EQ(doc.root().require("data").require("phases").elements().size(), 5U);
    EXPECT_EQ(slurp(cache_dir() / "index.ulix"), before);
}

} // namespace
} // namespace ulsp::test
