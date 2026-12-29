#include "jvm_receiver.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "text_scan.hpp"

namespace ulsp::analysis::extract::detail {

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
    receiver.path = receiver.path && !(kotlin && lower);
    return receiver;
}

} // namespace ulsp::analysis::extract::detail
