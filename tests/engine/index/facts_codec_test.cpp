#include "../../../analysis/src/resolve/file_record.hpp"
#include "../../../analysis/src/resolve/file_set.hpp"
#include "../../../analysis/src/resolve/shifted_facts.hpp"
#include "engine/cache/column_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "index_fixture.hpp"

#include <cstring>
#include <memory>

namespace ulsp::test {
namespace {

/// What was written, read back whole and as the lazy entry the resolver holds.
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

TEST(FactsCodec, PreservesNamespaceDirectiveSpans) {
    analysis::extract::FileFacts facts;
    facts.language = "cpp";
    facts.strings = "libStorefs";
    facts.namespace_directives.name.push_back({0, 3});
    facts.namespace_directives.statement.push_back({2, 22});
    facts.namespace_directives.scope.push_back({0, 40});
    facts.namespace_directives.scope_kind.push_back(analysis::extract::CppScope::anonymous);
    facts.namespace_aliases.name.push_back({8, 2});
    facts.namespace_aliases.target.push_back({0, 3});
    facts.namespace_aliases.statement.push_back({9, 20});
    facts.namespace_aliases.scope.push_back({0, 40});
    facts.namespace_aliases.scope_kind.push_back(analysis::extract::CppScope::space);
    facts.refs.context.push_back(analysis::extract::RefContext::type);
    facts.refs.name.push_back({3, 5});
    facts.refs.range.push_back({.bytes = {28, 33}});
    facts.refs.enclosing.push_back(analysis::extract::kNone);
    facts.refs.receiver.emplace_back();
    facts.refs.receiver_is_path.push_back(0);
    facts.refs.receiver_type.emplace_back();
    facts.refs.receiver_via.push_back(analysis::extract::TypeVia::none);
    const RoundTrip trip(facts);
    const auto& extracted = trip.written;
    const auto& restored = trip.eager->facts();
    ASSERT_EQ(restored.namespace_directives.size(), 1U);
    EXPECT_EQ(restored.str(restored.namespace_directives.name[0]), "lib");
    EXPECT_EQ(restored.namespace_directives.statement,
              extracted.facts().namespace_directives.statement);
    EXPECT_EQ(restored.namespace_directives.scope, extracted.facts().namespace_directives.scope);
    EXPECT_EQ(restored.namespace_directives.scope_kind,
              extracted.facts().namespace_directives.scope_kind);
    ASSERT_EQ(restored.namespace_aliases.size(), 1U);
    EXPECT_EQ(restored.str(restored.namespace_aliases.name[0]), "fs");
    EXPECT_EQ(restored.str(restored.namespace_aliases.target[0]), "lib");
    EXPECT_EQ(restored.namespace_aliases.statement, extracted.facts().namespace_aliases.statement);
    EXPECT_EQ(restored.namespace_aliases.scope, extracted.facts().namespace_aliases.scope);
    EXPECT_EQ(restored.namespace_aliases.scope_kind,
              extracted.facts().namespace_aliases.scope_kind);
}

TEST(FactsCodec, RoundTripsEveryReferenceFlag) {
    using analysis::extract::RefContext;
    using analysis::extract::TypeVia;
    analysis::extract::FileFacts facts;
    facts.language = "ruby";
    facts.strings = "GET";
    for (unsigned c = 0; c <= static_cast<unsigned>(RefContext::constant); ++c) {
        for (unsigned via = 0; via <= static_cast<unsigned>(TypeVia::member_path); ++via) {
            facts.refs.context.push_back(static_cast<RefContext>(c));
            facts.refs.name.push_back({0, 3});
            facts.refs.range.push_back({.bytes = {0, 3}});
            facts.refs.enclosing.push_back(analysis::extract::kNone);
            facts.refs.receiver.emplace_back();
            facts.refs.receiver_is_path.push_back((c + via) % 2 == 0 ? 1 : 0);
            facts.refs.receiver_type.emplace_back();
            facts.refs.receiver_via.push_back(static_cast<TypeVia>(via));
        }
    }
    const RoundTrip trip(facts);
    const auto& restored = trip.eager->facts().refs;
    EXPECT_EQ(restored.context, facts.refs.context);
    EXPECT_EQ(restored.receiver_via, facts.refs.receiver_via);
    EXPECT_EQ(restored.receiver_is_path, facts.refs.receiver_is_path);
}

TEST(FactsCodec, RoundTripsTheCppScopeColumns) {
    constexpr std::string_view source =
        "#pragma once\n#define LIMIT 4\n"
        "template<template<class> class M = lib::X, int N = 1> struct Box { using type = M<int>; "
        "};\n"
        "namespace lib { inline namespace v1 { class X {}; int f(X); } enum Color { red }; }\n"
        "using lib::f;\nusing Alias = int;\n#if LIMIT\nint extra;\n#endif\n"
        "template<class T> lib::X operator,(T, lib::X);\n"
        "int run() { lib::X x; return f(x); }\n";
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const RoundTrip trip(analysis::extract::extract_file_facts(*cpp, source, {}).value());
    const auto& want = trip.written.facts();
    ASSERT_EQ(want.cpp->usings.size(), 2U);
    ASSERT_FALSE(want.cpp->hidden.name.empty());
    ASSERT_EQ(want.cpp->macro.size() + want.cpp->conditionals.size(), 2U);
    ASSERT_EQ(want.cpp->inline_namespaces.size() + want.cpp->argument_call.size(), 2U);
    ASSERT_EQ(want.cpp->template_definition.size(), 2U);
    ASSERT_EQ(want.str(want.defs.name[want.cpp->template_definition[1]]), "operator,");
    ASSERT_TRUE(std::ranges::any_of(want.cpp->arity.shape, [](auto shape) {
        return (shape & analysis::extract::cpp_shape::simple_template) != 0;
    }));
    ASSERT_FALSE(want.bindings.at.empty());

    for (const auto* facts : {&trip.eager->facts(), &trip.lazy->surface()}) {
        const auto& got = *facts->cpp;
        EXPECT_TRUE(got.include_once);
        ASSERT_EQ(got.usings.size(), 2U);
        EXPECT_EQ(facts->str(got.usings.path[1]), "lib::f");
        EXPECT_EQ(got.usings.statement, want.cpp->usings.statement);
        EXPECT_EQ(got.usings.scope, want.cpp->usings.scope);
        EXPECT_EQ(got.usings.scope_kind, want.cpp->usings.scope_kind);
        EXPECT_EQ(got.usings.enumerators, want.cpp->usings.enumerators);
        ASSERT_EQ(got.hidden.size(), want.cpp->hidden.size());
        EXPECT_EQ(facts->str(got.hidden.name[0]), want.str(want.cpp->hidden.name[0]));
        EXPECT_EQ(got.hidden.at, want.cpp->hidden.at);
        EXPECT_EQ(got.hidden.scope, want.cpp->hidden.scope);
        EXPECT_EQ(got.hidden.scope_kind, want.cpp->hidden.scope_kind);
        EXPECT_EQ(facts->str(got.macro.at(0)), "LIMIT");
        EXPECT_EQ(got.macro_at, want.cpp->macro_at);
        EXPECT_EQ(got.conditionals, want.cpp->conditionals);
        EXPECT_EQ(got.condition, want.cpp->condition);
        EXPECT_EQ(got.inline_namespaces, want.cpp->inline_namespaces);
        EXPECT_EQ(got.template_definition, want.cpp->template_definition);
        ASSERT_EQ(got.template_kinds.size(), 2U);
        EXPECT_EQ(facts->str(got.template_kinds[0]), "mv");
        EXPECT_EQ(facts->str(got.template_kinds[1]), "t");
        EXPECT_EQ(got.template_parameter_owner, (std::vector<std::uint32_t>{0, 0, 1}));
        EXPECT_EQ(got.template_parameter_index, (std::vector<std::uint32_t>{0, 1, 0}));
        ASSERT_EQ(got.template_parameter_name.size(), 3U);
        EXPECT_EQ(facts->str(got.template_parameter_name[0]), "M");
        EXPECT_EQ(facts->str(got.template_parameter_name[1]), "N");
        EXPECT_EQ(facts->str(got.template_parameter_name[2]), "T");
        EXPECT_EQ(got.template_default_owner, (std::vector<std::uint32_t>{0}));
        EXPECT_EQ(got.template_default_parameter, (std::vector<std::uint32_t>{0}));
        ASSERT_EQ(got.template_default_type.size(), 1U);
        EXPECT_EQ(facts->str(got.template_default_type[0]), "lib::X");
        ASSERT_EQ(got.member_alias_owner.size(), 2U);
        EXPECT_EQ(got.member_alias_owner, want.cpp->member_alias_owner);
        EXPECT_EQ(facts->str(got.member_alias_name[0]), "type");
        EXPECT_EQ(facts->str(got.member_alias_target[0]), "M<int>");
        EXPECT_EQ(got.arity.function, want.cpp->arity.function);
        EXPECT_EQ(got.arity.least, want.cpp->arity.least);
        EXPECT_EQ(got.arity.most, want.cpp->arity.most);
        EXPECT_EQ(got.arity.parameters, want.cpp->arity.parameters);
        EXPECT_EQ(got.arity.shape, want.cpp->arity.shape);
        EXPECT_EQ(got.angled, want.cpp->angled);
        EXPECT_EQ(facts->bindings.at, want.bindings.at);
        EXPECT_EQ(facts->bindings.cpp_cv, want.bindings.cpp_cv);
    }
    ASSERT_FALSE(want.bindings.region.empty());
    EXPECT_EQ(trip.eager->facts().bindings.region, want.bindings.region);
    EXPECT_EQ(trip.lazy->surface().bindings.region, want.bindings.region);
    EXPECT_EQ(trip.eager->facts().cpp->argument_call, want.cpp->argument_call);
    EXPECT_EQ(trip.eager->facts().str(trip.eager->facts().cpp->argument_type.at(0)), "lib::X");
    ASSERT_EQ(want.cpp->arity.call.size(), 1U); // f(x)
    ASSERT_EQ(want.cpp->arity.function.size(), 3U);
    EXPECT_EQ(trip.eager->facts().cpp->arity.call, want.cpp->arity.call);
    EXPECT_EQ(trip.eager->facts().cpp->arity.passed, want.cpp->arity.passed);
    EXPECT_TRUE(trip.lazy->surface().cpp->argument_call.empty());
    EXPECT_TRUE(trip.lazy->surface().cpp->arity.call.empty());
}

TEST(FactsCodec, OnlyACppFileCarriesCppFacts) {
    const auto trip = [](const char* language, std::string_view source) {
        const auto* found = analysis::parse::LanguageRegistry::builtin().find(language);
        return RoundTrip(analysis::extract::extract_file_facts(*found, source, {}).value());
    };
    const auto python = trip("python", "def run():\n    return helper(1)\n");
    EXPECT_FALSE(python.written.facts().cpp.allocated());
    EXPECT_FALSE(python.eager->facts().cpp.allocated());
    EXPECT_FALSE(python.lazy->surface().cpp.allocated());
    EXPECT_TRUE(trip("cpp", "int run() { return helper(1); }\n").lazy->surface().cpp.allocated());
}

TEST(FactsCodec, PreservesCppParameterTypes) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto facts =
        analysis::extract::extract_file_facts(
            *cpp, "void f(const ns::Box& x, int* p, int n = 1, int (*cb)(double)) {}", {})
            .value();
    const RoundTrip trip(facts);
    for (const auto* restored : {&trip.eager->facts(), &trip.lazy->surface()}) {
        ASSERT_EQ(restored->cpp->parameter_type.size(), 4U);
        EXPECT_EQ(restored->cpp->parameter_offset, (std::vector<std::uint32_t>{7, 25, 33, 44}));
        EXPECT_EQ(restored->str(restored->cpp->parameter_type[0]), "const ns :: Box & ");
        EXPECT_EQ(restored->str(restored->cpp->parameter_type[1]), "int * ");
        EXPECT_EQ(restored->str(restored->cpp->parameter_type[2]), "int ");
        EXPECT_EQ(restored->str(restored->cpp->parameter_type[3]), "int ( * ) ( double ) ");
    }
    auto changed = facts;
    ++changed.cpp.edit().parameter_offset[0];
    EXPECT_FALSE(analysis::resolve::only_shifted(facts, changed));
}

TEST(FactsCodec, PreservesAllCppBindingCvFlags) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto facts =
        analysis::extract::extract_file_facts(*cpp,
                                              "struct X {}; void f(X a, const X& b, volatile X& c, "
                                              "const volatile X& d) {}",
                                              {})
            .value();
    ASSERT_GE(facts.bindings.size(), 4U);
    const auto expected = facts.bindings.cpp_cv;
    for (const auto flag : {0U, 1U, 2U, 3U}) {
        EXPECT_NE(std::find(expected.begin(), expected.end(), flag), expected.end());
    }
    const RoundTrip trip(facts);
    EXPECT_EQ(trip.eager->facts().bindings.cpp_cv, expected);
    EXPECT_EQ(trip.lazy->surface().bindings.cpp_cv, expected);
    EXPECT_EQ(trip.lazy->facts().bindings.cpp_cv, expected);
}

TEST(FactsCodec, PreservesOperatorReturnType) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto facts = analysis::extract::extract_file_facts(
                           *cpp, "struct X {}; X operator,(X a, X b) { return a; }", {})
                           .value();
    const RoundTrip trip(facts);
    bool found = false;
    for (std::size_t i = 0; i < facts.defs.size(); ++i) {
        if (facts.str(facts.defs.name[i]) == "operator,") {
            found = true;
            EXPECT_EQ(facts.str(facts.defs.type[i]), "X");
            EXPECT_EQ(trip.eager->facts().str(trip.eager->facts().defs.type[i]), "X");
        }
    }
    EXPECT_TRUE(found);
}

TEST(FactsCodec, PreservesFixedParameterOfVariadicFunction) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto facts =
        analysis::extract::extract_file_facts(*cpp,
                                              "struct X { static int member; void f(const int* "
                                              "value, ...) const && {} }; int X::member = 0;",
                                              {})
            .value();
    const RoundTrip trip(facts);
    for (const auto* restored : {&trip.eager->facts(), &trip.lazy->surface()}) {
        ASSERT_EQ(restored->cpp->parameter_type.size(), 1U);
        EXPECT_EQ(restored->str(restored->cpp->parameter_type[0]), "const int * ");
        EXPECT_EQ(restored->cpp->arity.shape[0] & 12, 12);
        for (const auto name : restored->bindings.name)
            EXPECT_NE(restored->str(name), "X");
    }
}

TEST(FactsCodec, ConditionalParametersDoNotClaimConcreteTypes) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto facts = analysis::extract::extract_file_facts(*cpp, R"cpp(void f(int n,
#if FEATURE
float x
#else
double x
#endif
) {})cpp",
                                                             {})
                           .value();
    ASSERT_GT(facts.defs.size(), 0U);
    const RoundTrip trip(facts);
    for (const auto* restored : {&trip.eager->facts(), &trip.lazy->surface()}) {
        EXPECT_TRUE(restored->cpp->parameter_type.empty());
    }
}

TEST(FactsCodec, MalformedParameterDoesNotClaimConcreteTypes) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto facts =
        analysis::extract::extract_file_facts(*cpp, "void f(int x, broken @ value) {}", {}).value();
    ASSERT_GT(facts.defs.size(), 0U);
    const RoundTrip trip(facts);
    for (const auto* restored : {&trip.eager->facts(), &trip.lazy->surface()}) {
        EXPECT_TRUE(restored->cpp->parameter_type.empty());
    }
}

TEST(FactsCodec, ValidatesEnclosingDefinitionIndices) {
    using namespace analysis::extract;
    for (const auto enclosing : {kNone, 0U, 1U, kNone - 1U}) {
        for (const auto scope : {kNone, 0U, 1U, kNone - 1U}) {
            SCOPED_TRACE(::testing::Message() << "enclosing=" << enclosing << " scope=" << scope);
            FileFacts facts;
            facts.defs.kind.push_back(DefKind::function);
            facts.defs.name.emplace_back();
            facts.defs.qualified_name.emplace_back();
            facts.defs.range.emplace_back();
            facts.defs.name_range.emplace_back();
            facts.defs.signature.emplace_back();
            facts.defs.doc.emplace_back();
            facts.defs.visibility.emplace_back();
            facts.defs.modifiers.push_back(0);
            facts.defs.parent.push_back(kNone);
            facts.defs.ordinal.push_back(0);
            facts.defs.type.emplace_back();
            facts.refs.context.push_back(RefContext::inherit);
            facts.refs.name.emplace_back();
            facts.refs.range.emplace_back();
            facts.refs.enclosing.push_back(enclosing);
            facts.refs.receiver.emplace_back();
            facts.refs.receiver_is_path.push_back(0);
            facts.refs.receiver_type.emplace_back();
            facts.refs.receiver_via.push_back(TypeVia::none);
            facts.bindings.name.emplace_back();
            facts.bindings.type.emplace_back();
            facts.bindings.scope.push_back(scope);
            const indexer::Extracted extracted({}, std::move(facts), {indexer::DefDigest{}});
            cache::ByteWriter writer;
            cache::encode_extracted(writer, extracted);
            const auto backing = std::make_shared<const std::string>(writer.take());
            cache::ByteReader eager_reader(*backing, "enclosing fixture");
            cache::ByteReader lazy_reader(*backing, "lazy enclosing fixture");
            const auto lazy = cache::decode_extracted(lazy_reader, backing);
            if ((enclosing != kNone && enclosing >= 1U) || (scope != kNone && scope >= 1U)) {
                EXPECT_THROW(cache::decode_extracted(eager_reader), cache::CacheRejected);
                EXPECT_THROW(lazy->surface(), cache::CacheRejected);
                EXPECT_THROW(lazy->facts(), cache::CacheRejected);
            } else {
                EXPECT_NO_THROW(cache::decode_extracted(eager_reader));
                EXPECT_NO_THROW(lazy->surface());
                EXPECT_NO_THROW(lazy->facts());
            }
        }
    }
}

/// The entry of `facts` is refused, read whole or lazily.
void expect_refused(const char* what, analysis::extract::FileFacts facts) {
    SCOPED_TRACE(what);
    const auto digests = std::vector<indexer::DefDigest>(facts.defs.size());
    const indexer::Extracted extracted({}, std::move(facts), digests);
    cache::ByteWriter writer;
    cache::encode_extracted(writer, extracted);
    const auto bytes = std::make_shared<const std::string>(writer.take());
    cache::ByteReader eager(*bytes, "bad facts");
    EXPECT_THROW(cache::decode_extracted(eager), cache::CacheRejected);
    cache::ByteReader reader(*bytes, "lazy bad facts");
    const auto lazy = cache::decode_extracted(reader, bytes);
    EXPECT_THROW(lazy->surface(), cache::CacheRejected);
    EXPECT_THROW(lazy->facts(), cache::CacheRejected);
}

TEST(FactsCodec, RejectsInvalidMemberAliasOwner) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    auto facts =
        analysis::extract::extract_file_facts(*cpp, "struct Box { using type = int; };", {})
            .value();
    ASSERT_EQ(facts.cpp->member_alias_owner.size(), 1U);
    facts.cpp.edit().member_alias_owner[0] = static_cast<std::uint32_t>(facts.defs.size());
    expect_refused("member alias owner", std::move(facts));
}

TEST(FactsCodec, RejectsMalformedMemberAliasColumns) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto valid =
        analysis::extract::extract_file_facts(*cpp, "struct Box { using type = int; };", {})
            .value();
    ASSERT_EQ(valid.cpp->member_alias_owner.size(), 1U);
    auto bad = valid;
    bad.cpp.edit().member_alias_name[0] = {static_cast<std::uint32_t>(bad.strings.size()), 1};
    expect_refused("member alias name out of bounds", bad);
    bad = valid;
    bad.cpp.edit().member_alias_target[0] = {static_cast<std::uint32_t>(bad.strings.size()), 1};
    expect_refused("member alias target out of bounds", bad);
    bad = valid;
    bad.cpp.edit().member_alias_name.clear();
    expect_refused("member alias name column length", bad);
    bad = valid;
    bad.cpp.edit().member_alias_target.clear();
    expect_refused("member alias target column length", bad);
}

TEST(FactsCodec, RefusesColumnsThatPointPastEachOther) {
    using analysis::extract::FileFacts;
    const auto facts = [](const char* language, std::string_view source) {
        const auto* found = analysis::parse::LanguageRegistry::builtin().find(language);
        return analysis::extract::extract_file_facts(*found, source, {}).value();
    };
    const auto cpp = facts("cpp", "class A { int b() { Store s; return s.get(); } };\n");
    ASSERT_GT(cpp.bindings.size(), 0U);
    ASSERT_GT(cpp.defs.size(), 1U);
    EXPECT_NO_THROW(RoundTrip(cpp).eager->facts());
    const auto python = facts("python", "from a import b, c\n\ndef test_x():\n    s = Store()\n");
    ASSERT_EQ(python.imports.bound_names.size(), 2U);
    ASSERT_GT(python.tests.size(), 0U);
    EXPECT_NO_THROW(RoundTrip(python).eager->facts());
    const auto broken = [](FileFacts copy, auto&& change) {
        change(copy);
        return copy;
    };
    expect_refused("a C++ binding without its offset",
                   broken(cpp, [](FileFacts& f) { f.bindings.at.clear(); }));
    expect_refused("a C++ binding without its cv flags",
                   broken(cpp, [](FileFacts& f) { f.bindings.cpp_cv.clear(); }));
    expect_refused("invalid cv flags", broken(cpp, [](FileFacts& f) { f.bindings.cpp_cv[0] = 8; }));
    expect_refused("cv flags in another language", broken(python, [](FileFacts& f) {
                       f.bindings.cpp_cv.resize(f.bindings.size());
                   }));
    expect_refused("an offset in another language",
                   broken(python, [](FileFacts& f) { f.bindings.at.resize(f.bindings.size()); }));
    expect_refused("a parent that is no row",
                   broken(cpp, [](FileFacts& f) { f.defs.parent.back() = 99; }));
    expect_refused("a parent that is the row",
                   broken(cpp, [](FileFacts& f) { f.defs.parent.front() = 0; }));
    expect_refused("a bound name past the last",
                   broken(python, [](FileFacts& f) { f.imports.bound_count[0] = 3; }));
    expect_refused("a test on no definition",
                   broken(python, [](FileFacts& f) { f.tests.def[0] = 99; }));
}

TEST(FactsCodec, RefusesMalformedTemplateMetadata) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    const auto valid =
        analysis::extract::extract_file_facts(*cpp, "template<class T> struct Box {};\n", {})
            .value();
    ASSERT_EQ(valid.cpp->template_definition.size(), 1U);
    auto bad = valid;
    bad.cpp.edit().template_kinds.clear();
    expect_refused("missing kind", bad);
    bad = valid;
    bad.cpp.edit().template_definition[0] = static_cast<std::uint32_t>(bad.defs.size());
    expect_refused("invalid definition", bad);
    bad = valid;
    bad.cpp.edit().template_definition.push_back(bad.cpp->template_definition[0]);
    bad.cpp.edit().template_kinds.push_back(bad.cpp->template_kinds[0]);
    expect_refused("duplicate definition", bad);
    bad = valid;
    bad.strings += "x";
    bad.cpp.edit().template_kinds[0] = {static_cast<std::uint32_t>(bad.strings.size() - 1), 1};
    expect_refused("invalid kind", bad);
    bad = valid;
    bad.cpp.edit().template_kinds[0] = {static_cast<std::uint32_t>(bad.strings.size()), 1};
    expect_refused("invalid string", bad);
    bad = valid;
    bad.cpp.edit().template_parameter_owner[0] = 1;
    expect_refused("invalid parameter owner", bad);
    bad = valid;
    bad.cpp.edit().template_parameter_index[0] = 1;
    expect_refused("invalid parameter index", bad);
    bad = valid;
    bad.cpp.edit().template_parameter_name[0] = {};
    expect_refused("empty parameter name", bad);
    bad = valid;
    bad.cpp.edit().template_parameter_owner.push_back(0);
    bad.cpp.edit().template_parameter_index.push_back(0);
    bad.cpp.edit().template_parameter_name.push_back(bad.cpp->template_parameter_name[0]);
    expect_refused("duplicate parameter", bad);
}

TEST(FactsCodec, PreservesPreprocessorSensitivity) {
    analysis::extract::FileFacts facts;
    facts.language = "cpp";
    facts.cpp_preproc_sensitive = true;
    const RoundTrip trip(facts);
    EXPECT_TRUE(trip.eager->facts().cpp_preproc_sensitive);
    const auto& lazy = trip.lazy;
    EXPECT_FALSE(lazy->decoded());
    EXPECT_TRUE(lazy->surface().cpp_preproc_sensitive);
    EXPECT_FALSE(lazy->decoded());
    EXPECT_TRUE(lazy->facts().cpp_preproc_sensitive);
}

} // namespace
} // namespace ulsp::test
