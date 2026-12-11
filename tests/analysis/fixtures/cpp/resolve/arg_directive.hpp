// Fixture for case 5: argument-dependent lookup.
// arg_directive.hpp: defines namespace arg with type T and function f
namespace arg {
struct T {};

int f(const T&);
} // namespace arg