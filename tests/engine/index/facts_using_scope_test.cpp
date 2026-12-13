#include "engine/cache/column_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/index/file_record.hpp"

#include <gtest/gtest.h>

namespace ulsp::test {
TEST(FactsCodec, RejectsUsingDeclarationOutsideScope) {
    for (const auto scope : {analysis::extract::Span{0, 10}, analysis::extract::Span{25, 40},
                             analysis::extract::Span{0, 25}, analysis::extract::Span{40, 0}}) {
        analysis::extract::FileFacts facts;
        facts.using_declarations.name.emplace_back();
        facts.using_declarations.statement.push_back({20, 30});
        facts.using_declarations.scope.push_back(scope);
        const indexer::Extracted extracted({}, std::move(facts), {});
        cache::ByteWriter writer;
        cache::encode_extracted(writer, extracted);
        const auto bytes = writer.take();
        cache::ByteReader reader(bytes, "using declaration scope fixture");
        EXPECT_THROW(cache::decode_extracted(reader), cache::CacheRejected);
    }
}

} // namespace ulsp::test
