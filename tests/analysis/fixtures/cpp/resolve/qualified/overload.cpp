#include "numbers.hpp"

namespace app::calc {
// `parse(int)` in numbers.hpp, `parse(double)` in real.hpp it includes: an
// overload set, never one of them by preference.
int half() {
    return num::parse(0.5);
}
} // namespace app::calc
