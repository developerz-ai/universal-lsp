// The columns of a stored FileFacts come back as they were written.
#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/facts_source.hpp"
#include "cache/facts_checks.hpp"
#include "engine/cache/column_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/core/arena.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
    facts.namespace_directives.edit().name.push_back({0, 3});
    facts.namespace_directives.edit().statement.push_back({2, 22});
    facts.namespace_directives.edit().scope.push_back({0, 40});
    facts.namespace_directives.edit().scope_kind.push_back(analysis::extract::CppScope::anonymous);
    facts.namespace_aliases.edit().name.push_back({8, 2});
    facts.namespace_aliases.edit().target.push_back({0, 3});
    facts.namespace_aliases.edit().statement.push_back({9, 20});
    facts.namespace_aliases.edit().scope.push_back({0, 40});
    facts.namespace_aliases.edit().scope_kind.push_back(analysis::extract::CppScope::space);
    facts.refs.context.push_back(analysis::extract::RefContext::type);
    facts.refs.name.push_back({3, 5});
    facts.refs.range.push_back({.bytes = {28, 33}});
    facts.refs.enclosing.push_back(analysis::extract::kNone);
    facts.refs.receiver.emplace_back();
    facts.refs.receiver_is_path.push_back(0);
    facts.refs.receiver_type.emplace_back();
    facts.refs.receiver_via.push_back(analysis::extract::TypeVia::none);
    facts.refs.guarded.push_back(0);
    facts.refs.mixin.push_back(0);
    const RoundTrip trip(facts);
    const auto& extracted = trip.written;
    const auto& restored = trip.eager->facts();
    ASSERT_EQ(restored.namespace_directives->size(), 1U);
    EXPECT_EQ(restored.str(restored.namespace_directives->name[0]), "lib");
    EXPECT_EQ(restored.namespace_directives->statement,
              extracted.facts().namespace_directives->statement);
    EXPECT_EQ(restored.namespace_directives->scope, extracted.facts().namespace_directives->scope);
    EXPECT_EQ(restored.namespace_directives->scope_kind,
              extracted.facts().namespace_directives->scope_kind);
    ASSERT_EQ(restored.namespace_aliases->size(), 1U);
    EXPECT_EQ(restored.str(restored.namespace_aliases->name[0]), "fs");
    EXPECT_EQ(restored.str(restored.namespace_aliases->target[0]), "lib");
    EXPECT_EQ(restored.namespace_aliases->statement,
              extracted.facts().namespace_aliases->statement);
    EXPECT_EQ(restored.namespace_aliases->scope, extracted.facts().namespace_aliases->scope);
    EXPECT_EQ(restored.namespace_aliases->scope_kind,
              extracted.facts().namespace_aliases->scope_kind);
}

// The last context, every TypeVia beside it, the path flag and the guarded
// flag share one byte.
TEST(FactsCodec, RoundTripsEveryReferenceFlag) {
    using analysis::extract::RefContext;
    using analysis::extract::TypeVia;
    analysis::extract::FileFacts facts;
    facts.language = "ruby";
    facts.strings = "GET";
    for (unsigned c = 0; c <= static_cast<unsigned>(RefContext::association); ++c) {
        for (unsigned via = 0; via <= static_cast<unsigned>(TypeVia::member_path); ++via) {
            facts.refs.context.push_back(static_cast<RefContext>(c));
            facts.refs.name.push_back({0, 3});
            facts.refs.range.push_back({.bytes = {0, 3}});
            facts.refs.enclosing.push_back(analysis::extract::kNone);
            facts.refs.receiver.emplace_back();
            facts.refs.receiver_is_path.push_back((c + via) % 2 == 0 ? 1 : 0);
            facts.refs.receiver_type.emplace_back();
            facts.refs.receiver_via.push_back(static_cast<TypeVia>(via));
            facts.refs.guarded.push_back(c % 3 == 0 ? 1 : 0);
            facts.refs.mixin.push_back(c % 2 == 0 ? 1 : 0);
        }
    }
    const RoundTrip trip(facts);
    const auto& restored = trip.eager->facts().refs;
    EXPECT_EQ(restored.context, facts.refs.context);
    EXPECT_EQ(restored.receiver_via, facts.refs.receiver_via);
    EXPECT_EQ(restored.receiver_is_path, facts.refs.receiver_is_path);
    EXPECT_EQ(restored.guarded, facts.refs.guarded);
    EXPECT_EQ(restored.mixin, facts.refs.mixin);
}

// Where a type's name is written is told by the row of a definition: one that the file does not
// have fails as any other index does, for the resolver looks the name up from there.
TEST(FactsCodec, RefusesATypeWrittenInNoDefinition) {
    const auto with = [](std::string_view type) {
        const auto* java = analysis::parse::LanguageRegistry::builtin().find("java");
        auto facts =
            analysis::extract::extract_file_facts(*java, "class A { int size; }\n", {}).value();
        const auto at = static_cast<std::uint32_t>(facts.strings.size());
        facts.strings += type;
        facts.defs.type[1] = {at, static_cast<std::uint32_t>(type.size())};
        return facts;
    };
    for (const auto* type : {"in:2:Kit", "in:0/1:Kit", "in:*:Kit", "List<in:1:Kit>"}) {
        EXPECT_NO_THROW(RoundTrip{with(type)}) << type;
    }
    for (const auto* type : {"in:3:Kit", "in:1/9:Kit make()", "List<in:4:Kit>"}) {
        EXPECT_THROW(RoundTrip{with(type)}, cache::CacheRejected) << type;
    }
}

// Every C++ column, from real source, through the eager decode and the lazy
// surface another file's lookup reads.
TEST(FactsCodec, RoundTripsTheCppScopeColumns) {
    constexpr std::string_view source =
        "#pragma once\n#define LIMIT(a, b) a##b, NEXT(b)\n"
        "namespace lib { inline namespace v1 { class X {}; int f(lib::X); } enum Color { red }; }\n"
        "using lib::f;\nusing Alias = int;\n#if LIMIT\nint extra;\n#endif\n"
        "int run() { lib::X x; return f(x) + g(extra); }\n";
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const RoundTrip trip(analysis::extract::extract_file_facts(*cpp, source, {}).value());
    const auto& want = trip.written.facts();
    ASSERT_EQ(want.cpp->usings.size(), 2U);
    ASSERT_FALSE(want.cpp->hidden.name.empty());
    ASSERT_EQ(want.cpp->macro.size() + want.cpp->conditionals.size(), 2U);
    ASSERT_EQ(want.cpp->inline_namespaces.size(), 1U);
    ASSERT_EQ(want.cpp->argument_call.size(), 2U); // `f(x)`, and `g(extra)` of a type unknown
    ASSERT_FALSE(want.bindings.at.empty());
    ASSERT_NE(want.arity->bare.at(0), 0U); // `lib::X` has a path, `X` has none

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
        EXPECT_EQ(got.macro_makes, want.cpp->macro_makes);
        EXPECT_EQ(got.handed.macro, want.cpp->handed.macro);
        EXPECT_EQ(got.handed.argument, want.cpp->handed.argument);
        EXPECT_EQ(facts->str(got.handed.to.at(0)), "NEXT");
        EXPECT_EQ(got.handed.index, want.cpp->handed.index);
        EXPECT_EQ(got.conditionals, want.cpp->conditionals);
        EXPECT_EQ(got.condition, want.cpp->condition);
        EXPECT_EQ(got.inline_namespaces, want.cpp->inline_namespaces);
        EXPECT_EQ(facts->arity->function, want.arity->function);
        EXPECT_EQ(facts->arity->least, want.arity->least);
        EXPECT_EQ(facts->arity->most, want.arity->most);
        EXPECT_EQ(facts->arity->parameters, want.arity->parameters);
        EXPECT_EQ(facts->arity->bare, want.arity->bare);
        EXPECT_EQ(facts->arity->shape, want.arity->shape);
        EXPECT_EQ(got.angled, want.cpp->angled);
        EXPECT_EQ(facts->bindings.at, want.bindings.at);
    }
    ASSERT_FALSE(want.bindings.region.empty());
    EXPECT_EQ(trip.eager->facts().bindings.region, want.bindings.region);
    EXPECT_EQ(trip.lazy->surface().bindings.region, want.bindings.region);
    EXPECT_EQ(trip.eager->facts().cpp->argument_call, want.cpp->argument_call);
    EXPECT_EQ(trip.eager->facts().str(trip.eager->facts().cpp->argument_type.at(0)), "lib::X");
    ASSERT_EQ(want.arity->call.size(), 2U);    // f(x), g(extra)
    ASSERT_EQ(want.cpp->given.ref.size(), 1U); // extra
    EXPECT_EQ(trip.eager->facts().cpp->given.ref, want.cpp->given.ref);
    EXPECT_EQ(trip.eager->facts().str(trip.eager->facts().cpp->given.to.at(0)), "g");
    EXPECT_EQ(trip.eager->facts().cpp->given.index, want.cpp->given.index);
    ASSERT_EQ(want.arity->function.size(), 3U); // f and run; extra: a variable has a row too
    EXPECT_EQ(trip.eager->facts().arity->call, want.arity->call);
    EXPECT_EQ(trip.eager->facts().arity->passed, want.arity->passed);
    // The surface keeps no such reference row to point at.
    EXPECT_TRUE(trip.lazy->surface().cpp->argument_call.empty());
    EXPECT_TRUE(trip.lazy->surface().arity->call.empty());
    EXPECT_TRUE(trip.lazy->surface().cpp->given.ref.empty());
}

// The resolver holds a surface per file: one of another language pays a pointer.
TEST(FactsCodec, OnlyACppFileCarriesCppFacts) {
    const auto trip = [](const char* language, std::string_view source) {
        const auto* found = analysis::parse::LanguageRegistry::builtin().find(language);
        return RoundTrip(analysis::extract::extract_file_facts(*found, source, {}).value());
    };
    const auto python = trip("python", "def run():\n    return helper(1)\n");
    EXPECT_FALSE(python.written.facts().cpp.allocated());
    EXPECT_FALSE(python.eager->facts().cpp.allocated());
    EXPECT_FALSE(python.lazy->surface().cpp.allocated());
    EXPECT_TRUE(
        trip("cpp", "int run(Row r) { return helper(r); }\n").lazy->surface().cpp.allocated());
}

// How many arguments a call passes is stored for the languages whose calls it decides, without
// the rest of what C++ has.
TEST(FactsCodec, OnlyALanguageThatCountsArgumentsCarriesTheCounts) {
    const auto trip = [](const char* language, std::string_view source) {
        const auto* found = analysis::parse::LanguageRegistry::builtin().find(language);
        return RoundTrip(analysis::extract::extract_file_facts(*found, source, {}).value());
    };
    EXPECT_FALSE(
        trip("python", "def run():\n    return helper(1)\n").lazy->surface().arity.allocated());
    const auto java = trip("java", "class A {\n  void run(int a, int b) { helper(1); }\n}\n");
    EXPECT_FALSE(java.lazy->surface().cpp.allocated());
    for (const auto* facts : {&java.written.facts(), &java.eager->facts()}) {
        ASSERT_TRUE(facts->arity.allocated());
        EXPECT_EQ(facts->arity->passed, java.written.facts().arity->passed);
        EXPECT_EQ(facts->arity->least, java.written.facts().arity->least);
        EXPECT_EQ(facts->arity->most, java.written.facts().arity->most);
    }
    EXPECT_FALSE(java.eager->facts().arity->passed.empty());
    EXPECT_FALSE(java.eager->facts().arity->most.empty());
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
            facts.refs.guarded.push_back(0);
            facts.refs.mixin.push_back(0);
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

// The resolver reads one column by another's rows, unchecked: none may point past it.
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
    const auto rust = facts("rust", "pub(in crate::a) use b::c;\n");
    ASSERT_EQ(rust.imports.restriction.size(), 1U);
    ASSERT_NE(rust.imports.restriction[0].length, 0U);
    EXPECT_NO_THROW(RoundTrip(rust).eager->facts());
    expect_refused("a restriction past the string pool", broken(rust, [](FileFacts& f) {
                       f.imports.restriction[0].offset =
                           static_cast<std::uint32_t>(f.strings.size());
                   }));
    const auto given = facts("rust", "a! { fn f() {} b! { fn g() {} } }\n");
    ASSERT_EQ(given.given->size(), 2U);
    EXPECT_EQ(RoundTrip(given).eager->facts().given->outer, given.given->outer);
    EXPECT_EQ(RoundTrip(given).eager->facts().given->text, given.given->text);
    expect_refused("a macro call in itself",
                   broken(given, [](FileFacts& f) { f.given.edit().outer[1] = 1; }));
    const auto route = facts("python", "from fastapi import FastAPI\napp = FastAPI()\n"
                                       "@app.get(\"/x\")\ndef x():\n    pass\n");
    ASSERT_EQ(route.routes->size(), 1U);
    ASSERT_NE(route.routes->handler[0], analysis::extract::kNone);
    EXPECT_NO_THROW(RoundTrip(route).eager->facts());
    expect_refused("a route row on its handler", broken(route, [](FileFacts& f) {
                       f.routes.edit().def[0] = f.routes->handler[0];
                   }));
    expect_refused("a route row on no definition", broken(route, [](FileFacts& f) {
                       f.routes.edit().def[0] = analysis::extract::kNone;
                   }));
}

// A cached string reference the resolver reads through FileFacts::str is refused at
// decode when it points past the pool: each column this format added, one by one.
TEST(FactsCodec, RefusesEachNewStringColumnPastThePool) {
    using analysis::extract::FileFacts;
    using analysis::extract::StrRef;
    const auto facts = [](const char* language, std::string_view source) {
        const auto* found = analysis::parse::LanguageRegistry::builtin().find(language);
        return analysis::extract::extract_file_facts(*found, source, {}).value();
    };
    const auto rust = facts("rust", "mod m { pub(super) use crate::a::b; }\n"
                                    "fn f() { println!(\"x\"); }\nm! { fn g() {} }\n");
    const auto js = facts("javascript", "import { f as run } from \"m\";\n");
    const auto cpp = facts("cpp", "using Count = int;\n"); // an alias alone has a hidden type
    const auto markdown = analysis::extract::extract_file_facts(
                              *analysis::parse::LanguageRegistry::builtin().find("markdown"),
                              "```py\ndef f(): pass\n```\n",
                              {.registry = &analysis::parse::LanguageRegistry::builtin(),
                               .stop = {},
                               .scratch = std::pmr::get_default_resource(),
                               .skip = {}})
                              .value();
    const auto past = StrRef{.offset = 1U << 30U, .length = 5};
    const auto check = [&](const char* what, const FileFacts& good,
                           std::vector<StrRef>& (*column)(FileFacts&)) {
        SCOPED_TRACE(what);
        auto copy = good;
        ASSERT_FALSE(column(copy).empty()) << "the fixture has no row to corrupt";
        EXPECT_NO_THROW(RoundTrip(good).eager->facts());
        column(copy).front() = past;
        expect_refused(what, std::move(copy));
    };
    check("imports.restriction", rust, [](FileFacts& f) -> auto& { return f.imports.restriction; });
    check("macro_names", rust, [](FileFacts& f) -> auto& { return f.macro_names; });
    check("given.macro", rust, [](FileFacts& f) -> auto& { return f.given.edit().macro; });
    check("snippet_languages", markdown, [](FileFacts& f) -> auto& { return f.snippet_languages; });
    check("imports.exported_names", js,
          [](FileFacts& f) -> auto& { return f.imports.exported_names; });
    check("cpp hidden.type", cpp, [](FileFacts& f) -> auto& { return f.cpp.edit().hidden.type; });
}

// The decoder checks every string reference column the facts headers declare.
TEST(FactsCodec, ChecksEveryStringColumn) {
    std::size_t columns = 0;
    for (const std::string name : {"file_facts.hpp", "cpp_facts.hpp"}) {
        const std::ifstream header(std::string(ULSP_REPO_ROOT) +
                                   "/analysis/include/analysis/extract/" + name);
        ASSERT_TRUE(header) << name << " not found under " << ULSP_REPO_ROOT;
        std::stringstream text;
        text << header.rdbuf();
        const auto declared = text.str();
        for (auto at = declared.find("std::vector<StrRef> "); at != std::string::npos;
             at = declared.find("std::vector<StrRef> ", at + 1)) {
            ++columns;
        }
    }
    const analysis::extract::FileFacts facts;
    EXPECT_EQ(cache::detail::string_columns(facts).size(), columns)
        << "a StrRef column of the facts headers is missing from string_columns";
}

/// The facts of `text`, as an index makes them.
analysis::extract::FileFacts extracted(const char* language, const std::string& text) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const core::ArenaScope scope;
    return analysis::extract::extract_file_facts(
               *registry.find(language), text,
               {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}})
        .value();
}

std::size_t times(std::string_view word, std::string_view text) {
    std::size_t out = 0;
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        ++out;
    }
    return out;
}

TEST(FactsCodec, ASurfaceKeepsTheTextItNamesAndNoOther) {
    const std::vector<std::pair<const char*, std::string>> files{
        {"python", "import os.path as where\n\n\nclass Till(Base):\n"
                   "    def total(self, rows=3):\n        self.sum = rows\n"
                   "        only_read(rows)\n"
                   "        return other_read.member('a/route')\n"},
        {"cpp", "#include <vector>\nnamespace shop { using std::vector; }\n"
                "/* only_read */ int shop::Till::total(int rows) { return only_read(rows); }\n"},
        {"typescript", "export { a as b } from './a';\n"
                       "export class Till extends Base { sum = only_read(1); }\n"},
        {"csharp", "class Till<T> : Base<T, int> { void Run() { only_read(); } }"},
        {"python", ""}};
    for (const auto& [language, text] : files) {
        const RoundTrip trip(extracted(language, text));
        auto whole = *trip.lazy->full();
        analysis::resolve::reduce_to_surface(whole);
        const auto& surface = trip.lazy->surface();
        if (std::string_view(language) == "csharp") {
            ASSERT_FALSE(surface.refs.csharp_identity.empty());
            EXPECT_EQ(surface.str(surface.refs.csharp_identity.front()), "Base`2");
        }
        const auto expected = cache::detail::string_columns(std::as_const(whole));
        const auto columns = cache::detail::string_columns(surface);
        std::vector<bool> named(surface.strings.size());
        for (std::size_t c = 0; c < columns.size(); ++c) {
            ASSERT_EQ(columns[c]->size(), expected[c]->size()) << language << " column " << c;
            for (std::size_t row = 0; row < columns[c]->size(); ++row) {
                const auto at = (*columns[c])[row];
                EXPECT_EQ(surface.str(at), whole.str((*expected[c])[row]))
                    << language << " column " << c;
                std::fill_n(named.begin() + at.offset, at.length, true);
            }
        }
        EXPECT_EQ(std::ranges::count(named, false), 0) << language << ": " << surface.strings;
        EXPECT_LE(times("total", surface.strings), 1U) << "a name, and the end of its whole name";
        EXPECT_EQ(surface.strings.find("only_read"), std::string::npos) << language;
        EXPECT_EQ(trip.lazy->full()->strings, trip.written.facts().strings) << "what is written";
    }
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
