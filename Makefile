CC = gcc
CFLAGS = -O3 -std=c99 -s -pthread
LDFLAGS = -lnuma
COMMON_SRCS = bench_args.c bench_latency.c bench_numa.c bench_time.c

all: ewrite eread

ewrite: ewrite.c $(COMMON_SRCS) bench_common.h bench_args.h bench_latency.h bench_numa.h bench_time.h
	$(CC) $(CFLAGS) ewrite.c $(COMMON_SRCS) -o $@ $(LDFLAGS)

eread: eread.c $(COMMON_SRCS) bench_common.h bench_args.h bench_latency.h bench_numa.h bench_time.h
	$(CC) $(CFLAGS) eread.c $(COMMON_SRCS) -o $@ $(LDFLAGS)

clean:
	rm -f ewrite eread
