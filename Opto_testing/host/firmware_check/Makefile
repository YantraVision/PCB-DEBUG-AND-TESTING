# Standalone build for the link-layer resilience testbench. Deliberately
# separate from ../Makefile -- never edits it, never shares its obj/.
# Compiles fresh copies of the same production link_layer sources
# (protocol.c/ftdi_serial.c/broker.c), completely unmodified, straight out
# of ../src/link_layer/; the only new source here is
# tb_protocol_resilience.c.
#
# Requires libftdi1 development headers, same as ../Makefile:
#   Debian/Ubuntu: sudo apt install libftdi1-dev
#
# Usage:
#   make      # builds tb_protocol_resilience
#   make run  # builds and runs it -- WITHOUT the broker daemon or
#             # client_a/client_b running (opens its own direct FTDI link,
#             # same constraint as ../tb/tb_pulse_catcher)
#   make clean

CC = gcc
LINKLAYER = ../src/link_layer
CFLAGS = -Wall -Wextra -O2 -std=c99 -I$(LINKLAYER) -I../src \
         $(shell pkg-config --cflags libftdi1 2>/dev/null)
LDLIBS = $(shell pkg-config --libs libftdi1 2>/dev/null || echo -lftdi1)

OBJDIR = obj
vpath %.c $(LINKLAYER)

SRC = protocol.c ftdi_serial.c broker.c tb_protocol_resilience.c
OBJ = $(addprefix $(OBJDIR)/,$(SRC:.c=.o))

.PHONY: all run clean

all: tb_protocol_resilience

tb_protocol_resilience: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

run: tb_protocol_resilience
	./tb_protocol_resilience

$(OBJDIR)/%.o: %.c
	@mkdir -p $(OBJDIR)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(OBJDIR) tb_protocol_resilience
