#include "analysis/resolve/resolver.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/core/arena.hpp"
#include "index_fixture.hpp"

namespace ulsp::test {
namespace {

struct RoundTrip {
    explicit RoundTrip(const analysis::extract::FileFacts& facts)
        : written({}, facts, std::vector<indexer::DefDigest>(facts.defs.size())) {
        cache::ByteWriter writer;
        cache::encode_extracted(writer, written);
        const auto bytes = std::make_shared<const std::string>(writer.take());
        cache::ByteReader reader(*bytes, "facts fixture");
        eager = cache::decode_extracted(reader);
        cache::ByteReader lazy_reader(*bytes, "lazy facts fixture");
        lazy = cache::decode_extracted(lazy_reader, bytes);
    }

    indexer::Extracted written;
    std::shared_ptr<const indexer::Extracted> eager;
    std::shared_ptr<const indexer::Extracted> lazy;
};

TEST(FactsCodec, CallArgumentPositionsAndLiteralTypesSurviveReload) {
    const core::ArenaScope scope;
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const RoundTrip trip(analysis::extract::extract_file_facts(
                             *cpp,
                             "void run() { call(missing(), 1, 1.0, 1.0f, 1.0L, 2147483648, "
                             "0x1p0, 0x1.fp2f, 0XAp-1L, 0x1f); }",
                             {.registry = &analysis::parse::LanguageRegistry::builtin(),
                              .stop = {},
                              .scratch = scope.resource(),
                              .skip = {}})
                             .value());
    for (const auto* facts : {&trip.written.facts(), &trip.eager->facts(), &trip.lazy->facts()}) {
        std::vector<std::string> types;
        for (const auto type : facts->cpp->argument_type)
            types.emplace_back(facts->str(type));
        EXPECT_EQ(types, (std::vector<std::string>{"?", "@int", "@double", "@float", "@long double",
                                                   "?", "@double", "@float", "@long double", "?"}));
    }
}

TEST(FactsCodec, HiddenFriendModifiersSurviveReload) {
    const core::ArenaScope scope;
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const RoundTrip trip(analysis::extract::extract_file_facts(
                             *cpp,
                             "namespace app {\n"
                             "struct X { friend void via(X); };\n"
                             "void run(X x) { via(x); }\n"
                             "}\n",
                             {.registry = &analysis::parse::LanguageRegistry::builtin(),
                              .stop = {},
                              .scratch = scope.resource(),
                              .skip = {}})
                             .value());
    for (const auto* facts : {&trip.written.facts(), &trip.eager->facts(), &trip.lazy->surface()}) {
        bool hidden = false;
        for (std::size_t i = 0; i < facts->defs.size(); ++i) {
            const auto name = facts->str(facts->defs.name[i]);
            if (name == "via")
                hidden = (facts->defs.modifiers[i] & analysis::extract::kCppFriend) != 0;
        }
        EXPECT_TRUE(hidden);
    }
    for (const auto& source :
         {analysis::resolve::in_memory(
              std::make_shared<const analysis::extract::FileFacts>(trip.written.facts())),
          std::static_pointer_cast<const analysis::resolve::FactsSource>(trip.eager),
          std::static_pointer_cast<const analysis::resolve::FactsSource>(trip.lazy)}) {
        analysis::resolve::Resolver resolver;
        const auto file = resolver.upsert("main.cpp", source);
        resolver.resolve([](auto, auto) {});
        bool found_adl = false;
        const auto& facts = resolver.surface(file);
        for (const auto& edge : resolver.edges(file)) {
            if (edge.from_def == analysis::extract::kNone ||
                edge.to.def == analysis::extract::kNone)
                continue;
            const auto from = facts.str(facts.defs.name[edge.from_def]);
            const auto name = resolver.surface(edge.to.file)
                                  .str(resolver.surface(edge.to.file).defs.name[edge.to.def]);
            found_adl |= from == "run" && name == "via" && edge.candidates == 0;
        }
        EXPECT_TRUE(found_adl);
    }
}
} // namespace
} // namespace ulsp::test
