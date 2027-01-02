// The table the build makes of the official plugins (analysis/official_languages.hpp)
// answers for a plugin nobody has loaded. Each row is held here against the plugin
// itself, and each language's extractor version against the bytes it has hashed since
// 0.4.1, spelled out below apart from the code that computes it: a version that moves
// without reason re-extracts every file of every user.
#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/official_languages.hpp"
#include "engine/core/hash.hpp"
#include "engine/plugin/official.hpp"
#include "engine/version.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp {
namespace {

using analysis::OfficialRow;
using plugin::QueryKind;

plugin::Plugin loaded(const OfficialRow& row) {
    plugin::LoadOptions options;
    options.official_grammars.emplace_back(row.id);
    return plugin::load_official_plugin(row.dir, options);
}

std::vector<std::string> strings(std::span<const std::string_view> list) {
    return {list.begin(), list.end()};
}

void frame(std::string& out, std::string_view part) {
    out += std::to_string(part.size()) + ":" + std::string(part);
}

void frame_all(std::string& out, const std::vector<std::string>& list) {
    frame(out, std::to_string(list.size()));
    for (const auto& name : list) {
        frame(out, name);
    }
}

/// The rules part of the hashed bytes: every field framed, every list behind its count.
std::string rules_bytes(const analysis::extract::ExtractionRules& r, std::string_view types) {
    std::string out;
    const auto number = [&out](auto value) {
        frame(out, std::to_string(static_cast<std::int64_t>(value)));
    };
    frame(out, r.qualifier);
    frame(out, r.module_qualifier);
    frame(out, r.setter_suffix);
    number(r.keywords.size());
    for (const auto& k : r.keywords) {
        frame(out, k.token);
        number(k.visibility);
        number(k.modifiers);
    }
    frame_all(out, r.wrappers);
    number(r.name_visibility);
    number(r.match_limit);
    const auto& rc = r.receivers;
    for (const bool set : {rc.arrow, rc.colon, rc.type_call, rc.literal, rc.any_case_literal,
                           rc.new_method, rc.implicit_self, rc.directory_package, rc.members_only,
                           rc.callable_fields, rc.agreeing_writes}) {
        frame(out, set ? "1" : "0");
    }
    number(rc.declarations);
    number(rc.unseen_names);
    frame_all(out, rc.globals);
    frame(out, types);
    if (!r.singular.empty()) {
        number(r.singular.size());
        for (const auto& [many, one] : r.singular) {
            frame(out, many);
            frame(out, one);
        }
    }
    if (!r.annotations.empty()) {
        frame_all(out, r.annotations);
    }
    if (!r.runs.empty()) {
        frame(out, "runs");
        number(r.runs.size());
        for (const auto& [method, calls, through, given, common] : r.runs) {
            frame(out, method);
            for (const auto* words : {&calls, &through, &given}) {
                frame_all(out, *words);
            }
            frame(out, common ? "1" : "0");
        }
    }
    return out;
}

/// A plugin's `types` table in those bytes, from the table as the plugin spells it. The
/// bindings name every field: one added to the schema stops this compiling until it is
/// said where it goes.
std::string type_bytes(const plugin::TypeRuleTables& tables) {
    const auto& [style, nodes, metatables, nullish, opaque, array_type, promise_type, primitives,
                 optional_type, union_type, object_members, nested_types, constructor,
                 class_factories, visibility_calls, ancestor_calls, attributes, never,
                 returns_receiver, rebinds_self, library_self, implicit_parameters, self_name,
                 closed_classes, strict_arity, open_classes, agreeing_writes, self_calls,
                 static_receivers, bare_members, properties_apart, doc_types, mutating, self_type,
                 wrappers] = tables;
    std::string out = style;
    frame(out, std::to_string(nodes.size()));
    for (const auto& rule : nodes) {
        const auto& [node, role, form, type, name, annotation, value, names, values, local_under,
                     parameters, result, body, type_parameters, object, property, callee, arguments,
                     field, key, shorthand, extends, modifier, present, absent, operators,
                     alternatives, assign, optional, method, isolated, constant, mixin, block] =
            rule;
        frame(out, node);
        frame(out, role);
        frame(out, form.empty() ? "wrapper" : form);
        frame(out, type);
        frame(out, name);
        frame(out, annotation);
        frame(out, value);
        frame(out, names);
        frame(out, values);
        frame(out, local_under);
        frame(out, parameters);
        frame(out, result);
        frame(out, body);
        frame(out, type_parameters);
        frame(out, object);
        frame(out, property);
        frame(out, callee);
        frame(out, arguments);
        frame(out, field);
        frame(out, key);
        frame(out, shorthand);
        frame(out, extends);
        frame(out, modifier);
        frame(out, present);
        frame(out, absent);
        frame_all(out, operators);
        frame_all(out, alternatives);
        frame(out, std::to_string((assign ? 1 : 0) + (optional ? 2 : 0) + (method ? 4 : 0) +
                                  (isolated ? 8 : 0) + (constant ? 16 : 0) + (mixin ? 32 : 0) +
                                  (block ? 64 : 0)));
    }
    frame(out, std::to_string(metatables.size()));
    for (const auto& [call, argument] : metatables) {
        frame(out, call);
        frame(out, std::to_string(argument));
    }
    for (const auto* list : {&nullish, &opaque, &primitives, &object_members, &class_factories,
                             &visibility_calls, &ancestor_calls, &never, &returns_receiver,
                             &rebinds_self, &library_self, &implicit_parameters}) {
        frame_all(out, *list);
    }
    frame(out, array_type);
    frame(out, promise_type);
    frame(out, optional_type);
    frame(out, union_type);
    frame(out, closed_classes ? "closed" : "open");
    frame(out, strict_arity ? "strict" : "loose");
    frame(out, nested_types);
    frame(out, constructor);
    frame(out, self_name);
    frame(out,
          std::to_string((open_classes ? 1 : 0) + (agreeing_writes ? 2 : 0) + (self_calls ? 4 : 0) +
                         (static_receivers ? 8 : 0) + (bare_members ? 16 : 0) +
                         (properties_apart ? 32 : 0) + (doc_types ? 64 : 0)));
    frame(out, std::to_string(attributes.size()));
    for (const auto& [call, prefix, reads, writes] : attributes) {
        frame(out, call);
        frame(out, prefix);
        frame(out, std::to_string((reads ? 1 : 0) + (writes ? 2 : 0)));
    }
    if (!mutating.empty()) { // absent, a table hashes what it did before them
        frame(out, std::to_string(mutating.size()));
        for (const auto& [type, methods] : mutating) {
            frame(out, type);
            frame_all(out, methods);
        }
    }
    // `promise_type` and `array_type` hand on what they hold without a row, but in C.
    auto rows = wrappers;
    const auto also = [&](const std::string& type, const std::vector<std::string>& gives,
                          std::uint32_t argument = 1) {
        const auto row = std::ranges::find_if(rows, [&](const plugin::TypeWrapperRule& w) {
            return std::ranges::find(w.types, type) != w.types.end();
        });
        if (row != rows.end()) {
            row->gives.insert(row->gives.end(), gives.begin(), gives.end());
        } else if (!type.empty()) {
            plugin::TypeWrapperRule made;
            made.types = {type};
            made.argument = argument;
            made.gives = gives;
            rows.push_back(std::move(made));
        }
    };
    if (style != "c") {
        also(promise_type, {"await"});
        also(array_type, {"[]", "for"});
    }
    if (style == "go") { // a channel, and the values of a map
        also("chan", {"recv", "range"});
        also("map", {"[]", "for"}, 2);
    }
    if (!self_type.empty() || !rows.empty()) {
        frame(out, self_type);
        frame(out, std::to_string(rows.size()));
        for (const auto& [types, argument, gives, keeps, makes, passes, wraps, through] : rows) {
            frame(out, std::to_string(argument) + (through ? "through" : ""));
            for (const auto* list : {&types, &gives, &keeps, &passes, &wraps}) {
                frame_all(out, *list);
            }
            frame(out, std::to_string(makes.size()));
            for (const auto& [type, by] : makes) {
                frame(out, type);
                frame_all(out, by);
            }
        }
    }
    return out;
}

TEST(LanguageTable, HoldsARowForEveryPluginAndGrammar) {
    EXPECT_EQ(analysis::official_rows().size(), plugin::official_plugins().size());
    EXPECT_EQ(analysis::official_rows().size(), analysis::grammars().size());
    for (const auto& grammar : analysis::grammars()) {
        EXPECT_NE(analysis::find_official_row(grammar.id), nullptr) << grammar.id;
    }
    EXPECT_EQ(analysis::find_official_row("klingon"), nullptr);
}

TEST(LanguageTable, EveryRowSaysWhatItsPluginSays) {
    for (const OfficialRow& row : analysis::official_rows()) {
        SCOPED_TRACE(std::string(row.dir));
        const plugin::Plugin p = loaded(row);
        ASSERT_EQ(p.manifest.languages.size(), 1U);
        const auto& lang = p.manifest.languages.front();
        EXPECT_EQ(row.id, lang.id);
        EXPECT_EQ(strings(row.extensions), lang.extensions);
        EXPECT_EQ(strings(row.shared_extensions), lang.shared_extensions);
        EXPECT_EQ(strings(row.content_markers), lang.content_markers);
        EXPECT_EQ(strings(row.file_names), lang.filenames);
        EXPECT_EQ(strings(row.interpreters), lang.shebangs);
        EXPECT_EQ(strings(row.aliases), lang.aliases);
        EXPECT_EQ(strings(row.constructors), p.rules.receivers.constructors);
        EXPECT_EQ(row.family, p.rules.receivers.family);
        EXPECT_EQ(row.instance_separator, p.rules.receivers.instance_separator);
        EXPECT_EQ(row.foreign_names,
                  analysis::extract::rules_from_plugin(p).receivers.foreign_names);
        EXPECT_EQ(row.types, p.rules.types.has_value());

        const auto text = [&](std::string_view path) {
            return path.empty() ? std::string_view{} : plugin::official_file(row.dir, path);
        };
        EXPECT_EQ(text(row.tags), p.manifest.query(QueryKind::tags));
        EXPECT_EQ(text(row.facts), p.manifest.query(QueryKind::facts));
        EXPECT_EQ(text(row.locals), p.manifest.query(QueryKind::locals));
        EXPECT_EQ(text(row.injections), p.manifest.query(QueryKind::injections));
        EXPECT_EQ(text(row.highlights), p.manifest.query(QueryKind::highlights));
    }
}

TEST(LanguageTable, ExtractorVersionsHashTheBytesTheyAlwaysDid) {
    for (const OfficialRow& row : analysis::official_rows()) {
        SCOPED_TRACE(std::string(row.dir));
        const plugin::Plugin p = loaded(row);
        const auto& grammar = *analysis::find_grammar(row.id);
        const std::string& tags = p.manifest.query(QueryKind::tags);
        std::string bytes;
        frame(bytes, ULSP_VERSION_STRING);
        frame(bytes, analysis::parse::kExtractorRevision);
        frame(bytes, row.id);
        frame(bytes, std::to_string(ts_language_abi_version(grammar.language)));
        if (const auto* meta = ts_language_metadata(grammar.language)) {
            frame(bytes, std::to_string(meta->major_version) + "." +
                             std::to_string(meta->minor_version) + "." +
                             std::to_string(meta->patch_version));
        }
        frame(bytes, tags.empty() ? grammar.tags_query : std::string_view(tags));
        frame(bytes, p.manifest.query(QueryKind::facts));
        frame(bytes, p.manifest.query(QueryKind::locals));
        frame(bytes, p.manifest.query(QueryKind::injections));
        bytes += rules_bytes(analysis::extract::rules_from_plugin(p),
                             p.rules.types ? type_bytes(*p.rules.types) : std::string());
        EXPECT_EQ(analysis::parse::LanguageRegistry::builtin().find(row.id)->extractor_version(),
                  core::hash64(bytes));
    }
}

// Every field of a `types` table, each with a text of its own: two that trade places, or
// one left out, move these bytes even where no official plugin uses them yet.
TEST(LanguageTable, TheBytesOfATypesTable) {
    plugin::TypeRuleTables tables;
    tables.style = "python";
    tables.nullish = {"None"};
    tables.opaque = {"Any"};
    tables.array_type = "list";
    tables.promise_type = "Awaitable";
    tables.primitives = {"int", "str"};
    tables.optional_type = "Optional";
    tables.union_type = "Union";
    tables.closed_classes = true;
    tables.object_members = {"__str__"};
    tables.nested_types = "::";
    tables.constructor = "new";
    tables.class_factories = {"Struct.new"};
    tables.visibility_calls = {"private"};
    tables.ancestor_calls = {"include"};
    tables.attributes = {{.call = "attr_reader", .prefix = "@", .reads = true, .writes = false},
                         {.call = "attr_writer", .prefix = "", .reads = false, .writes = true}};
    tables.never = {"raise"};
    tables.returns_receiver = {"freeze"};
    tables.rebinds_self = {"instance_eval"};
    tables.library_self = {"launch"};
    tables.implicit_parameters = {"_1"};
    tables.self_name = "$this";
    tables.mutating = {{.type = "Array", .methods = {"append", "insert"}}};
    tables.self_type = "Self";
    tables.wrappers = {{.types = {"Opt"},
                        .argument = 2,
                        .gives = {"get()"},
                        .keeps = {"or()"},
                        .makes = {{.type = "Opt", .by = {"x()"}}},
                        .passes = {"map"},
                        .wraps = {"of"},
                        .through = true}};
    tables.nodes = {{.node = "n0",
                     .role = "binding",
                     .form = "generic",
                     .type = "t1",
                     .name = "n2",
                     .annotation = "a3",
                     .value = "v4",
                     .names = "n5",
                     .values = "v6",
                     .local_under = "l7",
                     .parameters = "p8",
                     .result = "r9",
                     .body = "b10",
                     .type_parameters = "t11",
                     .object = "o12",
                     .property = "p13",
                     .callee = "c14",
                     .arguments = "a15",
                     .field = "f16",
                     .key = "k17",
                     .shorthand = "s18",
                     .extends = "e19",
                     .modifier = "m20",
                     .present = "p21",
                     .absent = "a22",
                     .operators = {"+", "-"},
                     .alternatives = {"then", "else"},
                     .assign = true,
                     .optional = false,
                     .method = true}};
    tables.metatables = {{.call = "setmetatable", .argument = 2}};
    const std::string expected =
        "python1:1"
        "2:n07:binding7:generic2:t12:n22:a32:v42:n52:v62:l72:p82:r93:b103:t113:o123:p133:c143:a15"
        "3:f163:k173:s183:e193:m203:p213:a221:21:+1:-1:24:then4:else1:5"
        "1:112:setmetatable1:2"
        "1:14:None1:13:Any1:23:int3:str1:17:__str__1:110:Struct.new1:17:private1:17:include"
        "1:15:raise"
        "1:16:freeze1:113:instance_eval1:16:launch1:12:_1"
        "4:list9:Awaitable8:Optional5:Union6:closed5:loose2:::3:new5:$this1:0"
        "1:211:attr_reader1:@1:111:attr_writer0:1:2"
        "1:15:Array1:26:append6:insert"
        "4:Self1:3"
        "8:2through1:13:Opt1:15:get()1:14:or()1:13:map1:12:of1:13:Opt1:13:x()"
        "1:11:19:Awaitable1:15:await1:01:01:01:0" // `promise_type`, a row without being one
        "1:11:14:list1:22:[]3:for1:01:01:01:0";   // `array_type`
    EXPECT_EQ(analysis::types::fingerprint(analysis::types::from_plugin(tables)), expected);
    EXPECT_EQ(type_bytes(tables), expected) << "the transcription above";

    // Each flag on its own: those of a row, and six of the table, share one number.
    using Row = plugin::TypeNodeRule;
    constexpr std::array row_flags{&Row::assign,   &Row::optional, &Row::method, &Row::isolated,
                                   &Row::constant, &Row::mixin,    &Row::block};
    const std::string row = "1:n5:scope7:wrapper" + [] {
        std::string empty;
        for (int i = 0; i < 22; ++i) {
            empty += "0:";
        }
        return empty + "1:01:0"; // no operators, no alternatives
    }();
    plugin::TypeRuleTables flagged;
    flagged.style = "python";
    std::string rows = "python1:7"; // seven rows
    for (std::size_t i = 0; i < row_flags.size(); ++i) {
        auto& node = flagged.nodes.emplace_back();
        node.node = "n";
        node.role = "scope";
        node.*row_flags[i] = true;
        rows += row;
        frame(rows, std::to_string(1U << i));
    }
    const std::string flags = analysis::types::fingerprint(analysis::types::from_plugin(flagged));
    EXPECT_TRUE(flags.starts_with(rows)) << flags;

    using Table = plugin::TypeRuleTables;
    constexpr std::array table_flags{&Table::open_classes, &Table::agreeing_writes,
                                     &Table::self_calls,   &Table::static_receivers,
                                     &Table::bare_members, &Table::properties_apart,
                                     &Table::doc_types};
    for (std::size_t i = 0; i < table_flags.size(); ++i) {
        Table one;
        one.style = "python";
        one.*table_flags[i] = true;
        std::string end = "0:0:0:"; // nested_types, constructor, self_name
        frame(end, std::to_string(1U << i));
        end += "1:0"; // attributes
        EXPECT_TRUE(analysis::types::fingerprint(analysis::types::from_plugin(one)).ends_with(end))
            << i;
    }
}

// Two lists side by side are not one longer list, whatever their names are.
TEST(LanguageTable, ANameThatMovesToTheNextListMovesTheBytes) {
    using Table = plugin::TypeRuleTables;
    const auto bytes = [](const std::vector<std::string>& never,
                          const std::vector<std::string>& returns_receiver) {
        Table t;
        t.style = "ruby";
        t.never = never;
        t.returns_receiver = returns_receiver;
        return analysis::types::fingerprint(analysis::types::from_plugin(t));
    };
    EXPECT_NE(bytes({"raise", "|", "tap"}, {}), bytes({"raise"}, {"tap", "|"}));
    EXPECT_NE(bytes({"raise", "tap"}, {}), bytes({"raise"}, {"tap"}));
    EXPECT_NE(bytes({"1:0"}, {}), bytes({}, {"1:0"}));
    const auto row = [](const std::vector<std::string>& operators,
                        const std::vector<std::string>& alternatives) {
        Table t;
        t.style = "ruby";
        auto& node = t.nodes.emplace_back();
        node.node = "binary";
        node.role = "operator";
        node.operators = operators;
        node.alternatives = alternatives;
        return analysis::types::fingerprint(analysis::types::from_plugin(t));
    };
    EXPECT_NE(row({"or", "|", "left"}, {}), row({"or"}, {"left", "|"}));
}

// The same spec given as data has the version the table gives: a registry built from
// specs shares the built-in one's cache.
TEST(LanguageTable, ALanguageFromItsSpecHasTheBuiltInVersion) {
    for (const auto& language : analysis::parse::LanguageRegistry::builtin().languages()) {
        const analysis::parse::Language given(language->spec());
        EXPECT_EQ(given.extractor_version(), language->extractor_version()) << language->id();
    }
}

} // namespace
} // namespace ulsp
