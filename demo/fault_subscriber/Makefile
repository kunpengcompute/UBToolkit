CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
CFLAGS += -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS += -pie -Wl,-z,relro,-z,now

SUB_LDLIBS = -lxalarm
COMMON_OBJ = fault_subscriber_common.o

TARGETS = fault_subscriber_blocking fault_subscriber_callback oom_injector

.PHONY: all clean

all: $(TARGETS)

fault_subscriber_blocking: fault_subscriber_blocking.o $(COMMON_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(SUB_LDLIBS)

fault_subscriber_callback: fault_subscriber_callback.o $(COMMON_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(SUB_LDLIBS)

oom_injector: oom_injector.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

fault_subscriber_blocking.o fault_subscriber_callback.o fault_subscriber_common.o: fault_subscriber_common.h

clean:
	rm -f $(TARGETS) *.o
