// One function per case: each edge below names the call it is for.
#include "cache.h"
#include "store.h"

// Through what the source declares, in this file and in the headers.
int direct(struct store* s) {
    return s->ops->get(s, "k");
}

int chained(struct store* s) {
    return s->next->next->ops->get(s, "k");
}

int indexed(struct store* s) {
    return s->spares[1]->ops->get(s, "k");
}

void cached(cache_t* c) {
    c->ops->put(c, "k", 1);
}

int backed(cache_t* c) {
    return c->backing->ops->get(c->backing, "k");
}

int opened(void) {
    return store_open("p")->ops->get(0, "k");
}

int made(void) {
    return cache_new()->ops->get(0, "k");
}

int typedefed(store_ref r) {
    return r->ops->get(r, "k");
}

int local(struct store* given) {
    struct store *first = given, *second = given->next;
    return second->ops->get(second, "k");
}

int dereferenced(struct store* s) {
    return (*s).ops->get(s, "k");
}

// What stays unproven.
int unknown_source(void* any) {
    return ((struct store*)any)->ops->get(any, "k");
}

int conditional(struct store* s, cache_t* c) {
#ifdef USE_CACHE
    cache_t* pick = c;
#else
    struct store* pick = s;
#endif
    return pick->ops->get(0, "k");
}
