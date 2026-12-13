package com.acme.store;

public sealed interface Sealed permits One {}

record One(int size) implements Sealed {
    static One empty() {
        return new One(0);
    }
}
