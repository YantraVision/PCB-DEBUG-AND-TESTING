# TriggerBoard Host -- phase3/host

Linux daemon (`triggerboard_broker`) that owns the FTDI/UART link to the
FPGA board exclusively and exposes it to GUI/test clients over a Unix
domain socket. Two independent wire protocols are involved and must not be
confused:

- **broker <-> firmware**, over UART (`src/link_layer/protocol.h`,
  `src/link_layer/broker.c`): `[SOF][TYPE][payload][CRC][EOF]`, mirrors
  `firmware/protocol.h` byte for byte.
- **client <-> broker**, over the Unix socket (`src/app_layer/app_protocol.h`,
  `src/app_layer/app_server.c`): `[START][OPCODE][LEN][payload][CRC16]`.
  Unrelated framing, never reaches firmware.

Full design history and rationale: `../phase3_session_context.md`. For a
task-oriented "how do I integrate/extend this" guide, see `USAGE.md`.

## Layout

```
app/              triggerboard_broker's main()
src/              log.c/.h, debug_config.h -- shared by both layers below
src/link_layer/   broker <-> firmware (owns the FTDI/UART link)
src/app_layer/    client <-> broker (register meaning)
tb/               test clients (compiled into separate binaries, link against src/)
firmware_check/   link-layer resilience testbench, standalone build (own Makefile)
config/           runtime register address map
```

(The `src/` split is organizational only, for readability -- not a real
compile-time boundary. `app_layer/` still depends on `link_layer/`'s
headers, exactly as before; the Makefile just adds `-I` flags for both.)

## Files

### Top level

| File | Role |
|---|---|
| `Makefile` | Builds everything (see Build below). |
| `README.md` | This file -- layout, file-by-file reference, build commands. |
| `USAGE.md` | Task-oriented "how do I write a client / add a register / add an opcode" guide. |

### `app/`

| File | Role |
|---|---|
| `main.c` | `triggerboard_broker`'s entry point: parses `[socket_path] [config_path] [log_path]` args, loads the register map, opens the broker link, runs the socket server until shutdown. |

### `src/` -- shared by both layers

| File | Role |
|---|---|
| `log.c` / `log.h` | Offline append-only log file (functions still named `app_log_open()`/`app_log_line()`/`app_log_close()` -- only the filenames changed, to stop implying app-layer-only). `DUAL_LOG`/`DUAL_LOG_ERR` also echo to the console -- used for lifecycle events (connect/open/shutdown) only, not per-request traffic. Called from both layers below (tagged `[LINK]`/`[APP]` per line). |
| `debug_config.h` | Two build-time switches, `APP_DEBUG_LOG` (`app_layer/register_api.c`) and `LINK_DEBUG_LOG` (`link_layer/broker.c`) -- flip to 1 and rebuild for verbose wire-level tracing. One file, one switch per layer. |

There is no host-side copy of `trigger_regs.h` -- `../firmware/trigger_regs.h`
is the one and only register map reference. A host-side duplicate used to
exist here and quietly drifted out of date twice (a stale header comment,
and two later registers missing entirely); removed rather than re-synced,
so there's only one copy left to go stale.

### `src/link_layer/` -- broker <-> firmware

| File | Role |
|---|---|
| `protocol.c` / `protocol.h` | Wire framing constants (`TYPE_*`/`ERR_*`) shared with firmware, plus `crc16_ccitt()`. |
| `ftdi_serial.c` / `ftdi_serial.h` | Thin wrapper around `libftdi1`: open/close the FTDI USB-UART channel, write bytes, read one byte with a timeout. |
| `broker.c` / `broker.h` | Owns one `FtdiSerial` link. Builds/sends/parses `protocol.h` frames, retries on timeout/CRC error, runs the startup SYNC handshake, tracks retry/SYNC counters. Exposes `broker_config_write()`/`broker_word_write()`/`broker_word_read()`/`broker_reset_sequence()` -- addresses only, no register names. |

### `src/app_layer/` -- client <-> broker, register meaning

| File | Role |
|---|---|
| `register_map.h` / `register_map.c` | `RegisterId` enum + `RegisterMap` (address table), loaded at startup from `config/register_map.cfg` so an address change doesn't need a rebuild. |
| `register_api.h` / `register_api.c` | Translates named fields (`TriggerGenConfig`, `MachineInfo`, `ErrorStatus`) into `broker_*` address/data calls. Owns the real swRstn pulse (clear/write/set-and-hold), `syncError_Reg`'s auto-refresh (`register_api_refresh_sync_error()` -- OR of 4 live fault bits, read-modify-write; moved here from firmware), and the ack sequence (`register_api_run_ack_sequence()` -- level-gated on `errorAck`, no edge memory). |
| `app_protocol.h` | Client<->broker wire format: opcodes (`APP_OP_TRIGGER_GEN_CONFIG`, `APP_OP_MACHINE_INFO`, `APP_OP_RESET_SEQUENCE`, `APP_OP_STATUS_REQUEST`, plus the debug backdoor `APP_OP_RAW_WRITE`/`APP_OP_RAW_READ`) and their payload structs. |
| `app_server.c` / `app_server.h` | The Unix socket server: accepts multiple clients, round-robins pending requests, parses/dispatches `app_protocol.h` opcodes to `register_api.c`/`broker.c`, queues replies. Runs until SIGINT/SIGTERM. |

### `tb/` -- test clients

Full file table + a dedicated testing-flow section (prerequisites, run
order, what each command actually verifies): `tb/README.md`. Summary:

| File | Role |
|---|---|
| `app_client.c` / `app_client.h` | Client-side library for the `app_protocol.h` wire format. Used by every test client below. |
| `client_a_config.c` / `client_b_statuspoll.c` | "Client A"/"Client B" -- real dual-client traffic (config/control + status-poll/ack), meant to run together against one real broker. |
| `tb_pulse_catcher.c` | Automated real-silicon pulse assertions (run WITHOUT the broker). |
| `tb_multiclient.c` | Automated `MAX_CLIENTS`/round-robin/malformed-frame PASS/FAIL (socket-only). |
| `tb_silence_timeout.c` | Automated silence-timeout safety-reset PASS/FAIL (must run alone). |
| `ILA_SEQUENCES.md` | Step-by-step guide to watching each sequence live on `system_ila_0`. |
| `FLOWS.md` | Maps real reference-system behavior to which client exercises it. |

### `firmware_check/` -- link-layer resilience testbench

Standalone build, deliberately separate from every Makefile/directory
above -- its own `Makefile`, never edits `../Makefile` or shares its
`obj/`. Re-proves phase1's wire-corruption tests (bad CRC, dropped byte,
corrupted SOF, unknown TYPE, bad address mid bulk-write, duplicate write)
against phase3's current firmware, since `protocol.c`/`main.c` changed
since phase1 and none of those tests were ever re-run against the new
code (`phase3_session_context.md` section 48).

| File | Role |
|---|---|
| `tb_protocol_resilience.c` | Opens its own direct FTDI link (same pattern as `tb_pulse_catcher.c`). Corruption tests build/send raw frames by hand over `FtdiSerial`, bypassing `broker.c`'s `transact()` entirely -- no production file is modified to support this. Also covers a new duplicate-`TYPE_RESET_SEQUENCE` test (that opcode didn't exist in phase1). Run WITHOUT the broker daemon or `client_a`/`client_b` running. |
| `Makefile` | `make` / `make run` / `make clean` -- entirely self-contained, compiles fresh copies of `../src/link_layer/`'s sources unmodified. |

### `config/`

| File | Role |
|---|---|
| `register_map.cfg` | `NAME 0xADDRESS` per line, one per `RegisterId`. Not a source of truth -- generated from `../firmware/trigger_regs.h`'s `#define` values; regenerate by hand if those change. |

## Build

```
make                     # builds app/triggerboard_broker + all tb/ clients into obj/
make run-pulse-catcher   # run this one WITHOUT the broker running -- it opens its own
                         # direct FTDI link and can't share the USB device with the broker
make run                 # runs the broker with default socket/config/log paths
make run-client-a        # runs Client A
make run-client-b        # runs Client B (pure poll; pass args via shell for fault injection)
make run-multiclient     # MAX_CLIENTS/round-robin fairness/malformed-frame resync -- no hardware needed beyond the broker
make run-silence-timeout # run alone -- any other client's traffic resets firmware's silence timer
make clean
```

Requires `libftdi1` (`pkg-config libftdi1` or `-lftdi1` fallback). Object
files build into `obj/`, not alongside sources.
