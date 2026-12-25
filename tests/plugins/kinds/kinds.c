// What each construct of C is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
// clang-format off
#include <stdint.h>

#define LIMIT 8               // defs: macro LIMIT
#define SQUARE(x) ((x) * (x)) // defs: macro SQUARE

typedef unsigned long id_t; // defs: type id_t
typedef int (*compare_fn)(const void* a, const void* b); // defs: type compare_fn

struct point { // defs: struct point
    double x, y; // defs: field point.x | field point.y
    struct point* next; // defs: field point.next
};

union value { // defs: struct value
    int i; // defs: field value.i
};

enum color { RED, GREEN = 2 }; // defs: enum color | enum_member color.RED | enum_member color.GREEN

// A `typedef` of the tag's own name is that struct or enum, once.
typedef enum BinOpr { // defs: enum BinOpr
    OPR_ADD, // defs: enum_member BinOpr.OPR_ADD
    OPR_SUB // defs: enum_member BinOpr.OPR_SUB
} BinOpr;
typedef struct config { // defs: struct config
    int port; // defs: field config.port
} config;

// Of another name it is an alias beside it, and what has no tag has the alias's.
typedef struct shape { // defs: struct shape
    id_t id; // defs: field shape.id
    union { // the field `dims` is of a type with no name
        double side; // defs: field shape.dims.side
    } dims; // defs: field shape.dims
    double (*area)(const struct shape* self); // defs: field shape.area
} shape_t; // defs: type shape_t
typedef struct { // the name is at the end
    int left; // defs: field pair_t.left
} pair_t; // defs: struct pair_t
typedef enum { // and so is this one
    SMALL // defs: enum_member size_kind.SMALL
} size_kind; // defs: enum size_kind

typedef NS_ENUM(long, OrderState) { // defs: enum OrderState
    OrderStateOpen // defs: enum_member OrderState.OrderStateOpen
};

extern int shop_count; // defs: variable shop_count
int shop_count = 0; // defs: variable shop_count
static const double PI = 3.14; // defs: constant PI
const int primes[] = {2, 3}; // defs: constant primes
const char* const names[] = {"a"}; // defs: constant names
const char* cursor = "a"; // defs: variable cursor

double area(const shape_t* shape); // defs: function area
double area(const shape_t* shape) { // defs: function area
    enum color c = RED;
    double side = shape->dims.side;
    return side * side + c;
}
