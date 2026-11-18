CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter
LDLIBS  += -lubse-client -lxalarm -lpthread

SRC := src/migrate_demo.c
BIN := build/migrate_demo

.RECIPEPREFIX := >

all: $(BIN)

$(BIN): $(SRC)
> @mkdir -p $(dir $@)
> $(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

clean:
> rm -rf build

.PHONY: all clean
