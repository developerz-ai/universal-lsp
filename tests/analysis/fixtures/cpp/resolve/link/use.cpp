#include "wrap.hpp"

// The public Box's f is Base::f: never hidden.cpp's private Box::f.
int boxed(net::Box& box) {
    return box.f();
}

// A member through a chain of values is never the free client::notify.
void wired(Wire& w) {
    w.client.notify();
}

// A `static` function in an included header is this translation unit's own.
int helped() {
    return detail::helper();
}
