CC = gcc
CFLAGS = -O3 -std=c99 -s
COMMON_SRCS = bench_args.c bench_time.c

all: ewrite eread

ewrite: ewrite.c $(COMMON_SRCS) bench_common.h bench_args.h bench_time.h
	$(CC) $(CFLAGS) ewrite.c $(COMMON_SRCS) -o $@

eread: eread.c $(COMMON_SRCS) bench_common.h bench_args.h bench_time.h
	$(CC) $(CFLAGS) eread.c $(COMMON_SRCS) -o $@

clean:
	rm -f ewrite eread
