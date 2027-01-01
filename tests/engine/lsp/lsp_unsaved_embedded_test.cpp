// A struct of Go has a field of the name of each type it embeds, and the nearest field or method of
// that name is the one meant. Nothing is saved of who uses it, so no edge tells which that is.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <optional>
#include <string>

namespace ulsp::test {
namespace {

class LspUnsavedEmbedded : public LspBuffers {
protected:
    void SetUp() override {
        show({{"go.mod", "module shop\n"},
              {"meta/meta.go", "package meta\n\ntype Meta struct {\n\tName string\n}\n"},
              {"api/types.go", "package api\n\nimport \"shop/meta\"\n\n"
                               "type Pod struct {\n\tmeta.Meta\n}\n\n"
                               "type Deep struct {\n\tPod\n}\n\n"
                               "type Own struct {\n\tPod\n\tMeta string\n}\n\n"
                               "type OverOwn struct {\n\tOwn\n}\n\n"
                               "type Named struct {\n\tPod\n}\n\n"
                               "func (n Named) Meta() string { return \"n\" }\n\n"
                               "type Flat struct {\n\tMeta string\n}\n\n"
                               "type Mixed struct {\n\tDeep\n\tFlat\n}\n"},
              {"use/use.go", "package use\n\nimport \"shop/api\"\n\nvar _ api.Pod\n"}});
    }

    /// The places that a rename of the type writes once `line` is typed in a function of use.go.
    std::optional<Places> typed(const std::string& line) {
        edit("use/use.go", "var _ api.Pod\n",
             "func Run(pod api.Pod, deep api.Deep, own api.Own, over api.OverOwn, named api.Named, "
             "mixed api.Mixed) {\n\t" +
                 line + "\n}\n");
        return renamed(spot("meta/meta.go", "Meta"));
    }

    Places with(Places more) const {
        more.push_back(spot("meta/meta.go", "Meta"));
        more.push_back(spot("api/types.go", "Meta"));
        std::ranges::sort(more);
        return more;
    }
};

TEST_F(LspUnsavedEmbedded, TheFieldOfWhoEmbedsIt) {
    const auto places = typed("_, _, _ = pod.Meta, deep.Meta, api.Pod{Meta: pod.Meta}");
    EXPECT_EQ(places, with({spot("use/use.go", "Meta"), spot("use/use.go", "Meta", 1),
                            spot("use/use.go", "Meta", 2), spot("use/use.go", "Meta", 3)}));
}

TEST_F(LspUnsavedEmbedded, NotTheOneThatIsNearer) {
    EXPECT_EQ(typed("_, _ = own.Meta, api.Own{Meta: \"o\"}"), with({}));
}

TEST_F(LspUnsavedEmbedded, NotAMethodThatIsNearer) {
    EXPECT_EQ(typed("_ = named.Meta()"), with({}));
}

// Which is nearer is not worked out through others: the rename may ask, and writes none of them.
TEST_F(LspUnsavedEmbedded, NotWhatAnotherGivesToo) {
    const auto places = typed("_ = over.Meta");
    EXPECT_TRUE(!places || *places == with({}));
}

TEST_F(LspUnsavedEmbedded, NotWhatAnotherGivesFromNearer) {
    const auto places = typed("_ = mixed.Meta");
    EXPECT_TRUE(!places || *places == with({}));
}

} // namespace
} // namespace ulsp::test
