CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror -pedantic

.PHONY: all test clean

all: test_ub320i_protocol

test_ub320i_protocol: test_ub320i_protocol.c ../kernel/ub320i_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ub320i_protocol.c

test: test_ub320i_protocol
	./test_ub320i_protocol

clean:
	rm -f test_ub320i_protocol
