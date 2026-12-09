#include "aliases.hpp"

// A header's namespace-scope `using net::b::ping;` (aliases.hpp) is seen here.
int thirteenth() {
    return ping();
}
