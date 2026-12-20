#ifndef SHOP_STORE_H
#define SHOP_STORE_H

struct store;

struct store_ops {
    int (*get)(struct store* s, const char* key);
    void (*put)(struct store* s, const char* key, int value);
};

struct store {
    const struct store_ops* ops;
    struct store *next, *spares[2];
    int hits;
};

typedef struct store* store_ref;

struct store* store_open(const char* path);

#endif
