# Build and test the service.
include config.mk
-include local.mk

CC ?= cc
CFLAGS := -O2 -Wall
SRCS = $(wildcard src/*.c)
OBJS = $(SRCS:.c=.o)
PREFIX ?= /usr/local

define banner
@echo "==> $(1)"
endef

.PHONY: all clean test install

all: build/app

build/app: $(OBJS) | build
	$(CC) $(CFLAGS) -o $@ $^

build:
	mkdir -p build

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

test: all
	./build/app --self-test

install: all
	install -m 755 build/app $(DESTDIR)$(PREFIX)/bin/app

clean:
	rm -rf build $(OBJS)
