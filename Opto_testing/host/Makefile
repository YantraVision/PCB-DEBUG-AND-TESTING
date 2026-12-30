# Phase 3 broker daemon -- build against real hardware.
#
# Requires libftdi1 development headers, same as phase1/host/, e.g.:
#   Debian/Ubuntu: sudo apt install libftdi1-dev
#   Fedora:        sudo dnf install libftdi-devel
#
# Usage:
#   make             # builds app/triggerboard_broker + all tb/ clients
#   make run         # builds and runs the broker (config/register_map.cfg, default socket path)
#   make run-client-a / run-client-b  # builds and runs each test client (section 13.2)
#     (client_b optionally injects a fault first -- see its own header
#     comment / run it directly with extra args, section 23)
#   make run-pulse-catcher            # builds and runs the pulse-catcher testbench (section 19)
#   make run-multiclient              # builds and runs the multi-client behavior testbench (section 40)
#   make run-silence-timeout          # builds and runs the silence-timeout testbench -- run alone (section 40)
#   make clean

CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=c99 -Isrc -Isrc/link_layer -Isrc/app_layer \
         $(shell pkg-config --cflags libftdi1 2>/dev/null)
LDLIBS = $(shell pkg-config --libs libftdi1 2>/dev/null || echo -lftdi1)

# All .o files land in obj/, not next to their .c sources -- vpath tells
# make where to actually find each source file, so a single pattern rule
# below handles src/ (+ its link_layer/app_layer subdirs), tb/, and app/
# uniformly (no per-directory pattern rules needed, and no risk of one
# shadowing another, since no basename is duplicated across any of them).
# The extra -I flags above are a parallel need: #include resolution is
# the preprocessor's job, not make's, so both vpath and -Isrc/* have to
# be updated together whenever a source directory is added.
OBJDIR = obj
vpath %.c src src/link_layer src/app_layer tb app

# src/link_layer/ is a copy of phase1/host/src/'s link layer (broker.c/
# protocol.c/ftdi_serial.c); src/app_layer/ is this phase's own new
# app-layer files (register_map.c/register_api.c/app_server.c);
# log.c stays directly in src/, used by both layers (named "log", not
# "app_log", precisely because it isn't app-layer-only) -- see
# phase3_session_context.md section 7. phase1/ is never edited or
# rebuilt from here. This is a directory split for readability only --
# not a real compile-time boundary, since app_layer/ still depends on
# link_layer/'s headers (broker.h, protocol.h) same as always.
SRC = protocol.c ftdi_serial.c broker.c \
      register_map.c register_api.c app_server.c log.c
OBJ = $(addprefix $(OBJDIR)/,$(SRC:.c=.o))

# app_client.o is deliberately NOT part of $(OBJ) -- it's real
# client-side code (app_protocol.h wire format, no link-layer/FTDI
# dependency), only ever linked into the two Unix-socket tb/ test
# clients, never into app/triggerboard_broker itself
# (phase3_session_context.md section 13.2, mirroring phase1/host/
# Makefile's tb/broker_test_hooks.o split).
CLIENT_LIB = $(OBJDIR)/app_client.o

.PHONY: all run run-client-a run-client-b run-pulse-catcher run-multiclient run-silence-timeout clean

all: app/triggerboard_broker tb/client_a_config tb/client_b_statuspoll tb/tb_pulse_catcher \
     tb/tb_multiclient tb/tb_silence_timeout

app/triggerboard_broker: $(OBJDIR)/main.o $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

tb/client_a_config: $(OBJDIR)/client_a_config.o $(CLIENT_LIB) $(OBJDIR)/protocol.o
	$(CC) $(CFLAGS) -o $@ $^

tb/client_b_statuspoll: $(OBJDIR)/client_b_statuspoll.o $(CLIENT_LIB) $(OBJDIR)/protocol.o
	$(CC) $(CFLAGS) -o $@ $^

# Talks directly to the broker/register API (like tb_main.c did in
# phase1), not through the Unix-socket app-layer protocol -- needs the
# full link-layer + register-map/API object set, not $(CLIENT_LIB).
tb/tb_pulse_catcher: $(OBJDIR)/tb_pulse_catcher.o $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

# Socket-only, like client_a_config/client_b_statuspoll -- $(CLIENT_LIB),
# no link-layer/FTDI dependency.
tb/tb_multiclient: $(OBJDIR)/tb_multiclient.o $(CLIENT_LIB) $(OBJDIR)/protocol.o
	$(CC) $(CFLAGS) -o $@ $^

# Socket-only plus register_map.o (to resolve MACHINE_STATUS_OUT/CAM*_LIGHT
# addresses for its raw-read checks) -- still no link-layer/FTDI dependency,
# since it only ever talks to the broker over the Unix socket.
tb/tb_silence_timeout: $(OBJDIR)/tb_silence_timeout.o $(CLIENT_LIB) $(OBJDIR)/protocol.o $(OBJDIR)/register_map.o
	$(CC) $(CFLAGS) -o $@ $^

run: app/triggerboard_broker
	./app/triggerboard_broker

run-client-a: tb/client_a_config
	./tb/client_a_config

run-client-b: tb/client_b_statuspoll
	./tb/client_b_statuspoll

run-pulse-catcher: tb/tb_pulse_catcher
	./tb/tb_pulse_catcher

run-multiclient: tb/tb_multiclient
	./tb/tb_multiclient

run-silence-timeout: tb/tb_silence_timeout
	./tb/tb_silence_timeout

$(OBJDIR)/%.o: %.c
	@mkdir -p $(OBJDIR)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(OBJDIR) \
	      app/triggerboard_broker \
	      tb/client_a_config tb/client_b_statuspoll \
	      tb/tb_pulse_catcher tb/tb_multiclient tb/tb_silence_timeout
