/* Everyday C: every form a definition, an include or a use takes. */
#include "kinds.h"
#include "shop/store.h"

#include <stdio.h>
#include <stdlib.h>

#define LIMIT 8
#define SQUARE(x) ((x) * (x))
#define LOG(fmt, ...) fprintf(stderr, fmt, __VA_ARGS__)
#ifdef DEBUG
#define TRACE 1
#else
#define TRACE 0
#endif

typedef unsigned long id_t;
typedef struct point point_t;
typedef int (*compare_fn)(const void* a, const void* b);
typedef void handler_t(int signal);

enum color { RED, GREEN = 2, BLUE };

typedef enum {
    SMALL,
    LARGE,
} size_kind;

struct point {
    double x, y;
    struct point* next;
};

typedef struct shape {
    id_t id;
    char name[32];
    enum color color;

    union {
        double side;

        struct {
            double w, h;
        } rect;
    } dims;

    double (*area)(const struct shape* self);
    unsigned flags : 4;
} shape_t;

union value {
    int i;
    float f;
};

extern int shop_count;
int shop_count = 0;
static const char* const names[] = {"a", "b"};
static shape_t registry[LIMIT];
const double PI = 3.14159;

double shape_area(const shape_t* shape);
static int compare(const void* a, const void* b);
void (*signal_handler(int signal, void (*handler)(int)))(int);

static inline double square_area(const struct shape* self) {
    return SQUARE(self->dims.side);
}

double shape_area(const shape_t* shape) {
    return shape->area ? shape->area(shape) : 0.0;
}

static int compare(const void* a, const void* b) {
    const shape_t *left = a, *right = b;
    return (int)(left->id - right->id);
}

shape_t* shape_new(id_t id, double side) {
    shape_t* shape = calloc(1, sizeof(*shape));
    if (!shape)
        goto fail;
    shape->id = id;
    shape->dims.side = side;
    shape->area = square_area;
    shape->color = GREEN;
    shop_count++;
    return shape;
fail:
    LOG("no memory for %lu\n", id);
    return NULL;
}

double total(shape_t** shapes, size_t count) {
    double sum = 0;
    qsort(shapes, count, sizeof(*shapes), compare);
    for (size_t i = 0; i < count; i++) {
        struct point origin = {.x = 0, .y = 0};
        sum += shape_area(shapes[i]) + origin.x;
    }
    return sum;
}

int main(int argc, char** argv) {
    compare_fn fn = compare;
    union value v = {.i = argc};
    size_kind kind = v.i > 1 ? LARGE : SMALL;
    printf("%s %d %d\n", names[0], kind, fn != NULL);
    return store_open(argv[0]) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

#ifdef DEBUG
int debug_level = 1;
#endif

int traced(int value) {
#ifdef DEBUG
    int count = 0;
    value += count;
#endif
    return value;
}

#if LIMIT > 4
#ifdef DEBUG
int nested_level;
#endif
#else
int fallback_level;
#endif

/* A type written out where variables of it are declared stands beside them. */
struct meter {
    int unit;
} main_meter, *spare_meter, old_meters[2];

int read_meter(const struct meter* m) {
    return m->unit + main_meter.unit;
}

#ifdef HOOKS
struct meter* (*open_meter)(struct meter* from);
Meter* (*copy_meter)(Meter* from);
API Meter* (*spare_of)(Meter* from)ATTR;
Meter* first_meter(Meter* from);

int product(int a, int (*b)(int), int c) {
    a* (*b)(c);
    return a;
}
#endif
