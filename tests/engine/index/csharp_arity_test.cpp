#include "analysis/extract/file_facts.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/hash.hpp"
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

#include <tuple>

namespace ulsp::test {
namespace {

class QueuedSaveWatcher final : public watch::Watcher {
public:
    explicit QueuedSaveWatcher(std::vector<std::string>& written) : written_(written) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        for (auto& path : written_) {
            out.push_back({watch::WatchEvent::Kind::path, std::move(path)});
        }
        written_.clear();
    }

private:
    std::vector<std::string>& written_;
};

class CSharpArity : public IndexFixture {
protected:
    void expect_targets(const indexer::IndexSnapshot& snapshot, bool edited = false) {
        using analysis::graph::EdgeKind;
        using analysis::graph::Provenance;
        using Target = std::tuple<std::string, std::string, std::uint32_t, std::uint32_t>;
        const auto& graph = snapshot.graph();
        const auto exact = [&](std::string_view user, EdgeKind kind, std::string_view name,
                               std::string_view path, std::uint32_t begin, std::uint32_t end,
                               Provenance provenance = Provenance::resolved) {
            std::vector<Target> targets;
            bool found_user = false;
            for (std::uint32_t node = 0; node < graph.size(); ++node) {
                if (!graph.live(node)) {
                    continue;
                }
                const auto source = indexer::view(snapshot, node);
                if (source.path != "App/Use.cs" || source.name != user) {
                    continue;
                }
                found_user = true;
                for (const auto& edge : graph.out(node)) {
                    if ((edge.kind == EdgeKind::extends_candidate && kind == EdgeKind::extends) ||
                        (edge.kind == EdgeKind::extends && kind == EdgeKind::extends_candidate) ||
                        (edge.kind == EdgeKind::calls_candidate && kind == EdgeKind::calls)) {
                        ADD_FAILURE() << user << " has an unexpected candidate target";
                    }
                    if (edge.kind != kind) {
                        continue;
                    }
                    EXPECT_EQ(edge.provenance, provenance) << user;
                    const auto target = indexer::view(snapshot, edge.node);
                    const auto& ref = graph.ref(edge.node);
                    ASSERT_TRUE(target.row.has_value());
                    const auto& defs = snapshot.files()[ref.file]->extracted->surface().defs;
                    const auto range = defs.name_range[snapshot.row_def(ref.row)].bytes;
                    targets.emplace_back(target.path, target.name, range.begin, range.end);
                }
            }
            const auto expected =
                path.empty()
                    ? std::vector<Target>{}
                    : std::vector<Target>{{std::string(path), std::string(name), begin, end}};
            EXPECT_TRUE(found_user) << user;
            EXPECT_EQ(targets, expected) << user << " to " << name;
        };
        exact("A", EdgeKind::extends, "Till", "App/Plain.cs", 6, 10);
        exact("B", EdgeKind::extends, "Till", edited ? "" : "App/One.cs", 6, 10);
        exact("C", EdgeKind::extends, "Till", "App/Two.cs", 6, 10);
        exact("Desk", EdgeKind::extends, "Desk", "Lib/Library.cs", 13, 17);
        exact("Desk.Run", EdgeKind::calls, "Desk.Open", "Lib/Library.cs", 36, 40);
        exact("Outer.Inner", EdgeKind::extends, "Parent.Drawer", "App/Parent.cs", 28, 34);
        exact("D", EdgeKind::extends, "Only", "", 0, 0);
        exact("E", EdgeKind::extends, "Desk", "", 0, 0);
        exact("F", EdgeKind::extends, "GenericOnly.Till", "", 0, 0);
        exact("Ambiguous.Inner", EdgeKind::extends_candidate, "Parent.Drawer", "App/Parent.cs", 28,
              34, Provenance::heuristic);
    }
};

TEST(CSharpArityCodec, KnownZeroIsNotMissingIdentity) {
    const auto* lang = analysis::parse::LanguageRegistry::builtin().find("csharp");
    ASSERT_NE(lang, nullptr);
    auto extracted =
        analysis::extract::extract_file_facts(*lang, "class Till {} class Use : Till {}", {});
    auto facts = std::move(extracted).value();
    ASSERT_EQ(facts.defs.csharp_identity.size(), 2U);
    ASSERT_FALSE(facts.refs.csharp_identity.empty());
    facts.defs.csharp_identity.back() = {};
    const auto encode = [](const analysis::extract::FileFacts& f) {
        const indexer::Extracted stored({}, f, std::vector<indexer::DefDigest>(f.defs.size()));
        cache::ByteWriter writer;
        cache::encode_extracted(writer, stored);
        return std::make_shared<const std::string>(writer.take());
    };
    const auto bytes = encode(facts);
    cache::ByteReader reader(*bytes, "C# facts fixture");
    const auto decoded = cache::decode_extracted(reader, bytes);
    for (const auto* read : {&decoded->facts(), &decoded->surface()}) {
        ASSERT_EQ(read->defs.csharp_identity.size(), 2U);
        EXPECT_EQ(read->str(read->defs.csharp_identity.front()), "Till`0");
        EXPECT_TRUE(read->str(read->defs.csharp_identity.back()).empty());
        ASSERT_FALSE(read->refs.csharp_identity.empty());
        EXPECT_EQ(read->str(read->refs.csharp_identity.front()), "Till`0");
    }
    facts.refs.csharp_identity.front().offset = static_cast<std::uint32_t>(facts.strings.size());
    const auto malformed = encode(facts);
    cache::ByteReader bad(*malformed, "C# malformed identity fixture");
    EXPECT_ANY_THROW(cache::decode_extracted(bad));
}

TEST_F(CSharpArity, ExactTypesSurviveCheckpointAndOldFormatRebuild) {
    spit(repo() / "App/App.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                                    "<ProjectReference Include=\"../Lib/Lib.csproj\" />"
                                    "</ItemGroup></Project>");
    spit(repo() / "Lib/Lib.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\" />");
    spit(repo() / "App/Plain.cs", "class Till {}\nnamespace Decoy { class Desk {} }\n");
    spit(repo() / "App/One.cs", "class Till<T> {}\nclass Only<T> {}\n");
    spit(repo() / "App/Two.cs", "class Till<T,U> {}\n");
    spit(repo() / "Lib/Library.cs", "public class Desk<T,U> { public int Open() => 1; }\n");
    spit(repo() / "App/Parent.cs", "class Parent { public class Drawer {} }\n");
    spit(repo() / "App/Rivals.cs", "namespace Left { class Rival { public class Drawer {} } }\n"
                                   "namespace Right { class Rival {} }\n"
                                   "namespace GenericOnly { class Till<T> {} }\n");
    spit(repo() / "App/Use.cs", "using Decoy;\n"
                                "using Left;\n"
                                "using Right;\n"
                                "class A : Till {}\n"
                                "class B : Till<int> {}\n"
                                "class C : Till<int,string> {}\n"
                                "class Desk<T> : Desk<T,int> { int Run() => Open(); }\n"
                                "class Outer : Parent { class Inner : Drawer {} }\n"
                                "class D : Only {}\n"
                                "class E : global::Desk {}\n"
                                "class F : GenericOnly.Till {}\n"
                                "class Ambiguous : Parent, Rival { class Inner : Drawer {} }\n");
    {
        auto index = open();
        expect_targets(*index->settle().snapshot);
        ASSERT_TRUE(index->checkpoint());
    }
    {
        auto index = open();
        index->load_answers();
        ASSERT_EQ(index->load_report().source, indexer::LoadReport::Source::own);
        expect_targets(*index->snapshot());
    }
    const auto index_path = cache() / cache::index_file;
    auto bytes = slurp(index_path);
    constexpr std::size_t format_offset = 8;
    constexpr std::size_t checksum_offset = 32;
    ASSERT_GE(bytes.size(), checksum_offset + sizeof(std::uint64_t));
    cache::ByteWriter format;
    format.u32(40);
    bytes.replace(format_offset, sizeof(std::uint32_t), format.take());
    cache::ByteWriter checksum;
    checksum.u64(core::hash64(std::string_view(bytes).substr(0, checksum_offset)));
    bytes.replace(checksum_offset, sizeof(std::uint64_t), checksum.take());
    spit(index_path, bytes);
    std::vector<std::string> written;
    auto watched = options();
    watched.watcher = [&](const fs::path&) { return std::make_unique<QueuedSaveWatcher>(written); };
    auto rebuilt = open(std::move(watched));
    rebuilt->load_answers();
    EXPECT_EQ(rebuilt->load_report().source, indexer::LoadReport::Source::none);
    EXPECT_NE(rebuilt->load_report().discarded.find("format 40"), std::string::npos);
    expect_targets(*rebuilt->settle().snapshot);
    constexpr auto edited = "class Till<T,U,V> {}\nclass Only<T> {}\n";
    spit(repo() / "App/One.cs", edited);
    clock_.pass(std::chrono::minutes{1});
    written.emplace_back("App/One.cs");
    rebuilt->catch_up();
    ASSERT_TRUE(written.empty());
    const auto saved = rebuilt->settle();
    const auto file = saved.snapshot->file_index("App/One.cs");
    ASSERT_TRUE(file.has_value());
    ASSERT_EQ(saved.snapshot->files()[*file]->content, core::hash128(edited));
    ASSERT_FALSE(saved.apply.materialized);
    expect_targets(*saved.snapshot, true);
    const TempDir clean;
    auto fresh = open(options(clean.path()));
    expect_targets(*fresh->settle().snapshot, true);
}

} // namespace
} // namespace ulsp::test
