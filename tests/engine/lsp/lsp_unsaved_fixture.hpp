// Files that an editor has open and has changed, with nothing saved: what every request says then.
#ifndef ULSP_TESTS_ENGINE_LSP_UNSAVED_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_LSP_UNSAVED_FIXTURE_HPP

#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

using Places = std::vector<Loc>;

class LspBuffers : public LspNavigation {
protected:
    /// Writes and opens them, before anything is indexed.
    void show(std::map<std::string, std::string> files) {
        files_ = std::move(files);
        for (const auto& [path, text] : files_) {
            spit(repo() / path, text);
        }
        LspNavigation::SetUp();
        for (const auto& [path, text] : files_) {
            open(uri(path), text);
        }
    }

    /// The editor has `with` in place of the first `what` of the file, and saves nothing.
    void edit(const std::string& path, const std::string& what, const std::string& with) {
        auto& text = files_.at(path);
        const auto at = text.find(what);
        ASSERT_NE(at, std::string::npos) << path << " has no " << what;
        text.replace(at, what.size(), with);
        notify("textDocument/didChange", R"({"textDocument":{"uri":")" + uri(path) +
                                             R"(","version":)" + std::to_string(++version_) +
                                             R"(},"contentChanges":[{"text":)" + json_string(text) +
                                             "}]}");
    }

    /// Where `what` stands in the file for the `nth` time, as the editor has it.
    Loc spot(const std::string& path, const std::string& what, int nth = 0) const {
        const auto& text = files_.at(path);
        auto at = text.find(what);
        for (; nth > 0 && at != std::string::npos; --nth) {
            at = text.find(what, at + 1);
        }
        EXPECT_NE(at, std::string::npos) << path << " has no " << what;
        const auto before = text.substr(0, at);
        const auto line = std::ranges::count(before, '\n');
        const auto begin = before.rfind('\n') + 1; // npos + 1 is 0
        return {path, static_cast<std::uint32_t>(line), static_cast<std::uint32_t>(at - begin)};
    }

    /// Every place in the files that writes the word `name`, as the editor has them.
    std::vector<Loc> all_of(const std::string& name) const {
        const auto part = [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
        };
        std::vector<Loc> out;
        for (const auto& [path, text] : files_) {
            int nth = 0;
            for (auto at = text.find(name); at != std::string::npos;
                 at = text.find(name, at + 1), ++nth) {
                const auto end = at + name.size();
                if ((at == 0 || !part(text[at - 1])) && (end == text.size() || !part(text[end]))) {
                    out.push_back(spot(path, name, nth));
                }
            }
        }
        return out;
    }

    /// Opens a file that is not on the disk: `:e new.ts`.
    void create(const std::string& path, const std::string& text) {
        files_[path] = text;
        open(uri(path), text);
    }

    std::vector<Loc> definition(const std::string& path, std::uint32_t line,
                                std::uint32_t character) {
        const Reply r = request("textDocument/definition", at(uri(path), line, character));
        EXPECT_EQ(r.error(), 0) << r.message();
        return locations(r);
    }

    std::vector<Loc> references(const std::string& path, std::uint32_t line,
                                std::uint32_t character) {
        const Reply r =
            request("textDocument/references", R"({"textDocument":{"uri":")" + uri(path) +
                                                   R"("},"position":)" + position(line, character) +
                                                   R"(,"context":{"includeDeclaration":true}})");
        EXPECT_EQ(r.error(), 0) << r.message();
        return locations(r);
    }

    /// What is renamed there is called from then on. Go shows its other packages what begins with a
    /// capital alone.
    static std::string fresh(const std::string& path) {
        return path.ends_with(".go") ? "Fresh" : "fresh";
    }

    /// What a rename from there to `name` writes, "": to fresh(); nullopt where it refuses.
    std::optional<std::vector<Loc>> renamed(const std::string& path, std::uint32_t line,
                                            std::uint32_t character, const std::string& name = {}) {
        const Reply r = request("textDocument/rename",
                                R"({"textDocument":{"uri":")" + uri(path) + R"("},"position":)" +
                                    position(line, character) + R"(,"newName":")" +
                                    (name.empty() ? fresh(path) : name) + R"("})");
        EXPECT_NE(r.error(), static_cast<std::int64_t>(rpc::ErrorCode::content_modified))
            << "nobody edited anything: " << r.message();
        if (r.error() != 0) {
            return std::nullopt;
        }
        return edited_places(r);
    }

    std::vector<Loc> references(const Loc& from) {
        const auto& [path, line, character] = from;
        return references(path, line, character);
    }

    std::optional<std::vector<Loc>> renamed(const Loc& from, const std::string& name = {}) {
        const auto& [path, line, character] = from;
        return renamed(path, line, character, name);
    }

    /// Why a rename from there is refused; "" where it is not.
    std::string refusal(const Loc& from) {
        const auto& [path, line, character] = from;
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri(path) +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":")" + fresh(path) + R"("})")
            .message();
    }

    /// A rename from there is refused for one place alone, `bay/new.ts:3`: nothing proves what that
    /// means. A test that would take a refusal for an answer says so by this.
    void refused_for(const Loc& from, const std::string& place) {
        EXPECT_EQ(renamed(from), std::nullopt);
        const auto why = refusal(from);
        EXPECT_NE(why.find(": 1 of "), std::string::npos) << why;
        EXPECT_NE(why.find("/" + place + ")"), std::string::npos) << why;
    }

    /// `calls`: "incomingCalls" of what is there, or "outgoingCalls".
    Reply hierarchy(const std::string& calls, const std::string& path, std::uint32_t line,
                    std::uint32_t character) {
        const Reply prepared =
            request("textDocument/prepareCallHierarchy", at(uri(path), line, character));
        rpc::MutDoc d;
        const std::string item = d.write(d.copy(prepared.result().elements().at(0)));
        return request("callHierarchy/" + calls, R"({"item":)" + item + "}");
    }

    /// Where the callers of what is there are defined, or what it calls.
    std::vector<Loc> hierarchy_ends(const std::string& calls, const std::string& path,
                                    std::uint32_t line, std::uint32_t character) {
        const Reply r = hierarchy(calls, path, line, character);
        std::vector<Loc> out;
        for (const auto& call : r.result().elements()) {
            const auto end = call.require(calls == "incomingCalls" ? "from" : "to");
            out.push_back(loc(end.require("uri"), end.require("selectionRange")));
        }
        std::ranges::sort(out);
        return out;
    }

    /// The 0-based lines where the one caller of what is there calls it.
    std::vector<std::uint32_t> called_on(const std::string& path, std::uint32_t line,
                                         std::uint32_t character) {
        const Reply incoming = hierarchy("incomingCalls", path, line, character);
        EXPECT_EQ(incoming.result().elements().size(), 1U) << dump(incoming);
        std::vector<std::uint32_t> out;
        for (const auto& range :
             incoming.result().elements().at(0).require("fromRanges").elements()) {
            out.push_back(range.require("start").require("line").as_uint32());
        }
        return out;
    }

    std::map<std::string, std::string> files_; // as the editor has them
    int version_ = 1;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_LSP_UNSAVED_FIXTURE_HPP
