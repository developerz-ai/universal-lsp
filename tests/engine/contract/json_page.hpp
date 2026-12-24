// docs/engine/cli-json.md read as the schema it is: under each `## `command`` heading a
// table of `| field | type | meaning |`, and under `## Shapes` the objects several
// commands share. A command's real answer is held against its table.
//
// A field path is `hits[].name`; `<id>` stands for any key; a type ending in `?` is a
// field that may be left out.
#ifndef ULSP_TESTS_ENGINE_CONTRACT_JSON_PAGE_HPP
#define ULSP_TESTS_ENGINE_CONTRACT_JSON_PAGE_HPP

#include "engine/rpc/json.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

struct Field {
    /// string, integer, number, boolean, object or array.
    std::string type;
    /// The shape it is, or "".
    std::string shape;
    bool optional = false;
    bool seen = false;
    /// An object's by key, an array's one child under "[]".
    std::map<std::string, Field> fields;
};

class JsonPage {
public:
    explicit JsonPage(const std::filesystem::path& file);

    bool documents(const std::string& command) const { return commands_.contains(command); }

    /// What of `data` the table of `command` does not say, or says and `data` has not.
    /// `whole` false: an answer that stopped early may lack any field.
    std::vector<std::string> disagreements(const std::string& command, const rpc::JsonValue& data,
                                           bool whole = true);

    /// The fields no answer given so far had, as `command: field` or `shape name: field`.
    std::vector<std::string> unseen() const;

private:
    std::map<std::string, Field> commands_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CONTRACT_JSON_PAGE_HPP
