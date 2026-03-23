CC = gcc
CFLAGS = -O3 -std=c99 -s
LDFLAGS = -lnuma

all: ewrite eread

ewrite: ewrite.c
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

eread: eread.c
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -f ewrite eread
