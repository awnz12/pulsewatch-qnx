# PulseWatch — build with the QNX SDP 8.0 toolchain.
#
# Before building, load the SDP environment (path shown for a default
# install; adjust to where you installed the SDP):
#
#   source ~/qnx800/qnxsdp-env.sh
#   make
#
# That sets QNX_HOST / QNX_TARGET and puts qcc on your PATH.

CC      := qcc
TARGET  := gcc_ntox86_64
CFLAGS  := -V$(TARGET) -O2 -Wall -Wextra

all: pulsewatch

pulsewatch: src/pulsewatch.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f pulsewatch

.PHONY: all clean
