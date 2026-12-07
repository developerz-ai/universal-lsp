#include "server.h"

#include <stdlib.h>

#define MAX_CLIENTS 64

typedef struct config {
    int port;
    const char* host;
} config;

enum mode { MODE_DEV, MODE_PROD };

static int parse_port(const char* text) {
    return atoi(text);
}

config load_config(void) {
    config c;
    c.host = getenv("APP_HOST");
    c.port = parse_port(getenv("APP_PORT"));
    return c;
}

int main(int argc, char** argv) {
    config c = load_config();
    return c.port > 0 ? 0 : 1;
}
