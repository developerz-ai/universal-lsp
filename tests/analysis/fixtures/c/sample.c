#include "util.h"

#include <stdio.h>

typedef struct Point {
    int x;
    int y;
} Point;

enum Color { RED, GREEN };

static int counter;

/* Adds two numbers. */
static int add(int a, int b) {
    counter = a + b;
    return counter;
}

int main(void) {
    Point p = {1, 2};
    printf("%d\n", add(p.x, p.y));
    return 0;
}
