// C# records: which positional parameters declare a property.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <memory_resource>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// What a definition the queries report is, when it may be a record's parameter.
enum class RecordParameter : std::uint8_t {
    /// Its own definition: no record parameter, or one that is the record's property.
    property,
    /// No property of the record: its body declares one, or the parameter goes
    /// to a base that this file shows with a member of that name.
    elsewhere,
    /// Handed to a base that this file does not show whole: the record's
    /// property unless a base has one of its name (modifier::handed).
    handed,
};

/// The record declarations of a C# tree, by name, read once: on the first
/// parameter handed to a base, not by a walk over the siblings for each.
class CsharpRecords {
public:
    explicit CsharpRecords(std::pmr::memory_resource* scratch) : by_name_(scratch) {}

    /// What `def`, named `name`, is: `property` for anything but a parameter
    /// of a record's parameter list.
    RecordParameter classify(TSNode def, TSNode name, std::string_view source);

private:
    /// The one record called `base` beside `record` or around it, else a null
    /// node: none, or more than one.
    TSNode visible(TSNode record, std::string_view base, std::string_view source);

    struct Declared {
        TSNode record;
        TSNode scope; // its parent
    };

    const TSTree* tree_ = nullptr; // the tree `by_name_` holds the records of
    std::pmr::unordered_map<std::string_view, std::pmr::vector<Declared>> by_name_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
