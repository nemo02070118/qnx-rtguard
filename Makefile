CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -pthread
# Linux dev build: make        QNX build: make CC=qcc (with QNX SDP sourced)
rtguard: rtguard.c
	$(CC) $(CFLAGS) -o rtguard rtguard.c
run: rtguard
	./rtguard
test: rtguard
	./tests/run_tests.sh
clean:
	rm -f rtguard
