#ifndef SHOP_CACHE_H
#define SHOP_CACHE_H

#include "store.h"

struct cache;

struct cache_ops {
    int (*get)(struct cache* c, const char* key);
    void (*put)(struct cache* c, const char* key, int value);
};

typedef struct cache {
    const struct cache_ops* ops;
    struct store* backing;
} cache_t;

cache_t* cache_new(void);

#endif
