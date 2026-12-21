#include <stddef.h>

struct store;

struct store_ops {
    int (*get)(struct store* s, const char* key);
};

struct store {
    const struct store_ops* ops;
    struct store *next, *spares[2];
    int hits;
};

typedef struct cache {
    struct store* backing;
} cache_t;

typedef struct store* store_ref;
typedef int (*compare_fn)(int, int);

struct store* store_open(const char* path);

static struct store* first(struct store* s) {
    return s->next;
}

int (*pick(void))(int) {
    return NULL;
}

int run(cache_t* c, store_ref r, struct store** all, int (*cb)(int)) {
    struct store *s = c->backing, *t = first(s), copy;
    struct store* opened = store_open("p");
    int got = s->ops->get(s, "k") + r->hits;
    struct store* spare = s->spares[1];
    struct store* deref = (*s).next;
    compare_fn compare = NULL;
#ifdef BIG
    cache_t* pick = c;
#else
    struct store* pick = s;
#endif
    for (int i = 0; i < 2; i++) {
        struct store* each = all[i];
        each->hits = cb(i);
    }
    return got + pick->hits + copy.hits;
}
