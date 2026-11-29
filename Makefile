# SPDX-License-Identifier: MIT
# espux for Unix: libespux.a of the portable code (lib/) and of the Unix
# platform (platform/unix/), with the chip drivers (drivers/), which
# reach their chips through a bus call (a mock one in the tests). The
# ESP builds use idf/espux instead.
# Applications built with nolibc compile these sources themselves.
CC      ?= cc
AR      ?= ar
CFLAGS  ?= -O2 -Wall -Wextra -Wno-sign-compare
CPPFLAGS += -Iinclude

SRC = $(wildcard lib/*.c drivers/*.c platform/unix/*.c)
OBJ = $(SRC:.c=.o)

libespux.a: $(OBJ)
	$(AR) rcs $@ $(OBJ)

$(OBJ): include/*.h

test: libespux.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -o tests/run tests/lib_test.c libespux.a
	tests/run tests/out.png && python3 tests/png_check.py tests/out.png

clean:
	rm -f $(OBJ) libespux.a tests/run tests/out.png

.PHONY: test clean
