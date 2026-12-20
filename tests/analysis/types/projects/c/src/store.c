#include "store.h"

static int store_get(struct store* s, const char* key) {
    return s->hits;
}

static void store_put(struct store* s, const char* key, int value) {
    s->hits = value;
}

static const struct store_ops kOps = {store_get, store_put};

struct store* store_open(const char* path) {
    static struct store one = {&kOps, 0, {0, 0}, 0};
    return &one;
}
