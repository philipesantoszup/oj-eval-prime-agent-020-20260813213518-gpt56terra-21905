CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -O2

.PHONY: all clean
all: code

code: main.c buddy.c buddy.h utils.h
	$(CC) $(CFLAGS) -o $@ main.c buddy.c

clean:
	rm -f code test
