#ifndef ULSP_TESTS_ENGINE_LSP_NAVIGATION_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_LSP_NAVIGATION_FIXTURE_HPP

#include "lsp_fixture.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::test {

using Loc = std::tuple<std::string, std::uint32_t, std::uint32_t>; // path suffix, line, character

inline std::string dump(const Reply& r) {
    rpc::MutDoc d;
    return d.write(d.copy(r.doc->root()));
}

class LspNavigation : public LspFixture {
protected:
    void SetUp() override {
        spit(repo() / "src/shapes.ts", "export interface Shape {\n"
                                       "  area(): number;\n"
                                       "}\n"
                                       "export class Base {}\n"
                                       "export class Square extends Base implements Shape {\n"
                                       "  area(): number { return 1; }\n"
                                       "}\n");
        start();
        settle_index();
        main_ = uri("src/main.ts");
        open(main_, slurp(repo() / "src/main.ts"), "typescript");
    }

    /// `file` relative to the repo, for a location's uri.
    std::string relative(std::string_view location_uri) const {
        const std::string prefix = lsp::path_to_uri(fs::canonical(repo())) + "/";
        return location_uri.starts_with(prefix) ? std::string(location_uri.substr(prefix.size()))
                                                : std::string(location_uri);
    }

    Loc loc(const rpc::JsonValue& uri_value, const rpc::JsonValue& range) const {
        const auto start_pos = range.require("start");
        return {relative(uri_value.as_string()), start_pos.require("line").as_uint32(),
                start_pos.require("character").as_uint32()};
    }

    std::vector<Loc> locations(const Reply& r) const {
        std::vector<Loc> out;
        for (const auto& l : r.result().elements()) {
            out.push_back(loc(l.require("uri"), l.require("range")));
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    /// Every place that the answer to a rename edits, in whatever document.
    std::vector<Loc> edited_places(const Reply& r) const {
        std::vector<Loc> out;
        for (const auto& file : changed(r)) {
            for (const auto& edit : r.result().require("changes").require(file).elements()) {
                const auto start = edit.require("range").require("start");
                out.emplace_back(relative(file), start.require("line").as_uint32(),
                                 start.require("character").as_uint32());
            }
        }
        std::ranges::sort(out);
        return out;
    }

    std::string main_;
};

} // namespace ulsp::test
#endif // ULSP_TESTS_ENGINE_LSP_NAVIGATION_FIXTURE_HPP
