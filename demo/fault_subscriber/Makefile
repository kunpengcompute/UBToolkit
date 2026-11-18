CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra

SUB_LDLIBS = -lxalarm
COMMON_OBJ = fault_subscriber_common.o

TARGETS = fault_subscriber_blocking fault_subscriber_callback oom_injector

.PHONY: all clean

all: $(TARGETS)

fault_subscriber_blocking: fault_subscriber_blocking.o $(COMMON_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(SUB_LDLIBS)

fault_subscriber_callback: fault_subscriber_callback.o $(COMMON_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(SUB_LDLIBS)

oom_injector: oom_injector.o
	$(CC) $(CFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

fault_subscriber_blocking.o fault_subscriber_callback.o fault_subscriber_common.o: fault_subscriber_common.h

clean:
	rm -f $(TARGETS) *.o
