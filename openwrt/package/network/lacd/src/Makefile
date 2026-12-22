# SPDX-License-Identifier: GPL-2.0
CFLAGS ?= -O2
CFLAGS += -Wall -Wextra -Wno-unused-parameter -Wno-address-of-packed-member

lacd: lacd.o md5.o
	$(CC) $(LDFLAGS) -o $@ $^

clean:
	rm -f lacd *.o
