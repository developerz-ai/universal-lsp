#include "engine/cache/column_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/index/file_record.hpp"

#include <gtest/gtest.h>

namespace ulsp::test {
TEST(FactsCodec, RejectsUsingDeclarationOutsideScope) {
    for (const auto scope : {analysis::extract::Span{0, 10}, analysis::extract::Span{25, 40},
                             analysis::extract::Span{0, 25}, analysis::extract::Span{40, 0}}) {
        analysis::extract::FileFacts facts;
        auto& usings = facts.cpp.edit().usings;
        usings.path.emplace_back();
        usings.statement.push_back({20, 30});
        usings.scope.push_back(scope);
        usings.scope_kind.push_back(analysis::extract::CppScope::file);
        usings.enumerators.push_back(0);
        const indexer::Extracted extracted({}, std::move(facts), {});
        cache::ByteWriter writer;
        cache::encode_extracted(writer, extracted);
        const auto bytes = writer.take();
        cache::ByteReader reader(bytes, "using declaration scope fixture");
        EXPECT_THROW(cache::decode_extracted(reader), cache::CacheRejected);
    }
}

} // namespace ulsp::test
