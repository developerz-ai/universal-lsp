// Locals and parameters in every language with a locals query, one source for
// each under locals/. `‹tag›` stands before an identifier, and the identifiers
// of one tag are every occurrence of one variable: declared at the first, or at
// `‹tag!›`. Each occurrence is asked, so a name taken for another of its spelling
// fails at both. `‹tag^3:16›` is a use too, but a jump from it goes to that line and column:
// `path` of `{ path }: Route` binds a variable and reads the property. A tag in capitals is a name
// that other files may use and no index has under its spelling, PHP's `$total` of a file or of a
// promoted property: its rename is refused.
#include "lsp_navigation_fixture.hpp"

#include <filesystem>
#include <map>
#include <set>
#include <string_view>

namespace ulsp::test {
namespace {

constexpr std::string_view kOpen = "‹";
constexpr std::string_view kClose = "›";

struct Occurrence {
    std::uint32_t line = 0;
    std::uint32_t character = 0; // UTF-8
    std::uint32_t length = 0;
    std::string read; // where a jump from it goes, when that is not the variable
};

struct Variable {
    std::vector<Occurrence> uses;
    std::size_t declaration = 0;
};

struct Sample {
    std::string text;
    std::map<std::string, Variable> variables;
};

bool part_of_name(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$' ||
           static_cast<unsigned char>(c) >= 0x80U;
}

Sample read_sample(const std::string& marked) {
    Sample out;
    std::uint32_t line = 0;
    std::size_t line_start = 0;
    for (std::size_t i = 0; i < marked.size();) {
        const std::string_view rest = std::string_view(marked).substr(i);
        if (!rest.starts_with(kOpen)) {
            out.text += rest.front();
            if (rest.front() == '\n') {
                ++line;
                line_start = out.text.size();
            }
            ++i;
            continue;
        }
        const auto close = rest.find(kClose);
        std::string tag(rest.substr(kOpen.size(), close - kOpen.size()));
        i += close + kClose.size();
        std::size_t length = 0;
        while (i + length < marked.size() && part_of_name(marked[i + length]) &&
               !std::string_view(marked).substr(i + length).starts_with(kOpen)) {
            ++length;
        }
        const auto read = std::min(tag.find('^'), tag.size());
        const std::string goes(tag.substr(std::min(read + 1, tag.size())));
        tag.resize(read);
        const bool declares = tag.ends_with('!');
        if (declares) {
            tag.pop_back();
        }
        Variable& variable = out.variables[tag];
        if (declares) {
            variable.declaration = variable.uses.size();
        }
        variable.uses.push_back({line, static_cast<std::uint32_t>(out.text.size() - line_start),
                                 static_cast<std::uint32_t>(length), goes});
    }
    return out;
}

std::vector<std::string> samples() {
    std::vector<std::string> out;
    for (const auto& entry : fs::directory_iterator(ULSP_LSP_LOCALS)) {
        out.push_back(entry.path().filename().string());
    }
    std::ranges::sort(out);
    return out;
}

std::string extension(const std::string& language) {
    static const std::map<std::string, std::string> kExtensions{
        {"c", ".c"},          {"cpp", ".cpp"},     {"csharp", ".cs"},     {"elixir", ".ex"},
        {"go", ".go"},        {"java", ".java"},   {"javascript", ".js"}, {"kotlin", ".kt"},
        {"lua", ".lua"},      {"php", ".php"},     {"python", ".py"},     {"ruby", ".rb"},
        {"rust", ".rs"},      {"scala", ".scala"}, {"swift", ".swift"},   {"tsx", ".tsx"},
        {"typescript", ".ts"}};
    return kExtensions.at(language);
}

class LspLocals : public LspFixture, public testing::WithParamInterface<std::string> {
protected:
    void SetUp() override {
        const std::string file = GetParam();
        const std::string language = file.substr(0, file.find('.'));
        sample_ = read_sample(slurp(fs::path(ULSP_LSP_LOCALS) / file));
        const std::string path = "locals_sample" + extension(language);
        spit(repo() / path, sample_.text);
        start(R"(["utf-8"])");
        settle_index();
        doc_ = uri(path);
        open(doc_, sample_.text, language);
    }

    std::string where(const Occurrence& o) const {
        return std::to_string(o.line + 1) + ":" + std::to_string(o.character + 1);
    }

    std::vector<std::string> places(const std::vector<Occurrence>& uses) const {
        std::vector<std::string> out;
        out.reserve(uses.size());
        for (const auto& u : uses) {
            out.push_back(where(u));
        }
        std::ranges::sort(out);
        return out;
    }

    std::vector<std::string> ranges(const rpc::JsonValue& list) const {
        std::vector<std::string> out;
        for (const auto& item : list.elements()) {
            const auto at = item.require("range").require("start");
            out.push_back(std::to_string(at.require("line").as_uint32() + 1) + ":" +
                          std::to_string(at.require("character").as_uint32() + 1));
        }
        std::ranges::sort(out);
        return out;
    }

    std::string with(const Occurrence& o, const std::string& more) const {
        std::string params = at(doc_, o.line, o.character);
        params.pop_back();
        return params + "," + more + "}";
    }

    Sample sample_;
    std::string doc_;
};

TEST_P(LspLocals, EveryUseMeansItsVariable) {
    ASSERT_FALSE(sample_.variables.empty());
    for (const auto& [tag, variable] : sample_.variables) {
        const auto& declared = variable.uses[variable.declaration];
        const auto all = places(variable.uses);
        for (const auto& use : variable.uses) {
            SCOPED_TRACE("`" + tag + "` at " + where(use));
            const auto definition =
                request("textDocument/definition", at(doc_, use.line, use.character));
            EXPECT_EQ(ranges(definition.result()),
                      (std::vector{use.read.empty() ? where(declared) : use.read}))
                << dump(definition);
            const auto highlights =
                request("textDocument/documentHighlight", at(doc_, use.line, use.character));
            EXPECT_EQ(ranges(highlights.result()), all);
            const auto references = request("textDocument/references",
                                            with(use, R"("context":{"includeDeclaration":true})"));
            EXPECT_EQ(ranges(references.result()), all);
        }
    }
}

TEST_P(LspLocals, ARenameEditsEveryUseAndNothingElse) {
    for (const auto& [tag, variable] : sample_.variables) {
        const auto& use = variable.uses.back();
        SCOPED_TRACE("`" + tag + "` at " + where(use));
        const auto prepared =
            request("textDocument/prepareRename", at(doc_, use.line, use.character));
        if (std::isupper(static_cast<unsigned char>(tag.front())) != 0) {
            EXPECT_NE(prepared.message().find("which other files may use"), std::string::npos)
                << dump(prepared);
            continue;
        }
        ASSERT_EQ(prepared.error(), 0) << prepared.message();
        const auto renamed =
            request("textDocument/rename", with(use, R"("newName":"renamed_local")"));
        ASSERT_EQ(renamed.error(), 0) << renamed.message();
        const auto changes = renamed.result().require("changes");
        EXPECT_EQ(changed(renamed), std::set{doc_});
        EXPECT_EQ(ranges(changes.require(doc_)), places(variable.uses)) << dump(renamed);
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, LspLocals, testing::ValuesIn(samples()), [](const auto& test) {
    std::string name = test.param.substr(0, test.param.rfind('.'));
    std::ranges::replace(name, '.', '_');
    return name;
});

} // namespace
} // namespace ulsp::test
