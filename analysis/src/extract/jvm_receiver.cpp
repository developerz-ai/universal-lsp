#include "jvm_receiver.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "text_scan.hpp"

namespace ulsp::analysis::extract::detail {
namespace {

/// `Geo.Circle`: each name is spelled as a type's is.
bool spelled_as_types(std::string_view path) {
    for (;;) {
        if (path.empty() || path.front() < 'A' || path.front() > 'Z') {
            return false;
        }
        const auto dot = path.find('.');
        if (dot == std::string_view::npos) {
            return true;
        }
        path.remove_prefix(dot + 1);
    }
}

} // namespace

bool bare_reference(TSNode name) {
    const auto whole = parse::parent_of(name);
    return !ts_node_is_null(whole) &&
           std::string_view(ts_node_type(whole)) == "callable_reference" &&
           std::string_view(ts_node_type(ts_node_child(whole, 0))) == "::";
}

bool behind_colons(std::string_view source, TSNode name) {
    return source.substr(0, skip_back(source, ts_node_start_byte(name), space)).ends_with("::");
}

Receiver jvm_receiver_before(std::string_view source, TSNode of, MemberSyntax syntax, bool kotlin) {
    auto receiver = receiver_before(source, of, syntax);
    if (receiver.text.starts_with('@')) {
        receiver.text.remove_prefix(1);
    }
    const bool lower = !receiver.text.empty() && receiver.text[0] >= 'a' && receiver.text[0] <= 'z';
    receiver.path = receiver.path && (kotlin ? !lower : spelled_as_types(receiver.text));
    return receiver;
}

} // namespace ulsp::analysis::extract::detail
