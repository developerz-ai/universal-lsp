// C# records: which positional parameters declare a property.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <memory_resource>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace ulsp::analysis::extract::detail {

/// What a definition the queries report is, when it may be a record's parameter.
enum class RecordParameter : std::uint8_t {
    /// No parameter of a record's parameter list.
    none,
    /// The record's public property.
    property,
    /// No property of the record: its body declares one of that name.
    elsewhere,
    /// The record has a base class (`: Base(...)`): the record's property unless
    /// a base has an accessible one of its name (modifier::handed). Which `Base`
    /// the name binds to (namespaces, `using` aliases, other files) is the
    /// resolver's to prove, never this file's spelling.
    handed,
};

/// What the records of a C# tree make of their parameters, read once per
/// record: its body's member names and whether it has a base class.
class CsharpRecords {
public:
    explicit CsharpRecords(std::pmr::memory_resource* scratch) : records_(scratch) {}

    /// What `def`, named `name`, is: `none` for anything but a parameter of a
    /// record's parameter list.
    RecordParameter classify(TSNode def, TSNode name, std::string_view source);

private:
    struct Record {
        std::pmr::unordered_set<std::string_view> declared; // properties and fields of its body
        bool based = false;                                 // `: Base(...)`, a base class
    };

    const Record& record(TSNode node, std::string_view source);

    const TSTree* tree_ = nullptr; // the tree `records_` holds the records of
    std::pmr::unordered_map<const void*, Record> records_; // by node id
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
