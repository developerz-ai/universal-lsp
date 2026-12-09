#include "parser.hpp"

namespace app::edit {
namespace {
int helper() {
    return 0;
}
} // namespace

int syntax_error_count(int text) {
    return analysis::parse::parse(text) + helper();
}
} // namespace app::edit
