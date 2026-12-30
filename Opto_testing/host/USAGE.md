# TriggerBoard Host -- Developer Usage Guide

Practical, task-oriented guide for integrating with or extending
`phase3/host/`. This is not a repeat of `README.md` (file-by-file
reference) or `../phase3_session_context.md` (full design history/why) --
it's "I need to do X, what do I actually touch."

## 1. System at a glance

`app/triggerboard_broker` owns the FTDI/UART link to the FPGA
exclusively and exposes it to any number of clients over a Unix domain
socket. There are **two independent wire protocols** in this system --
don't confuse them:

- **Client <-> broker**, over the Unix socket (`app_protocol.h`) --
  covered in this file. This is what you use to integrate a new client.
- **Broker <-> firmware**, over UART (`src/link_layer/protocol.h`) --
  the broker's own internal concern. See `../firmware/USAGE.md` if
  you're extending that side (new register, new opcode reaching all the
  way to firmware).

## 2. Build

```
make                     # builds app/triggerboard_broker + all tb/ clients
make run                 # runs the broker (config/register_map.cfg, default socket path)
```

Full command list, including individual `tb/` targets, in `README.md`.
Requires `libftdi1` (`libftdi1-dev` at build time).

## 3. Client <-> broker wire protocol

Defined in `src/app_layer/app_protocol.h`:

```
[START(1B)=0xAA][OPCODE(1B)][LEN(2B, little-endian)][payload][CRC16(2B)]
```

`LEN` is payload length only. `CRC16` (`crc16_ccitt()`) covers
`OPCODE+LEN+payload`, excluding `START`. The payload struct is picked by
`OPCODE`; a no-payload request has `LEN=0`.

| Opcode | Payload | Direction |
|---|---|---|
| `APP_OP_TRIGGER_GEN_CONFIG` | `TriggerGenConfig` | request |
| `APP_OP_MACHINE_INFO` | `MachineInfo` | request |
| `APP_OP_RESET_SEQUENCE` | none | request |
| `APP_OP_STATUS_REQUEST` | none | request |
| `APP_OP_RAW_WRITE` / `APP_OP_RAW_READ` | `RawWrite` / `RawRead` | request -- debug backdoor, see below |
| `APP_OP_WRITE_ACK` | none | reply, success |
| `APP_OP_STATUS_REPLY` | `ErrorStatus` | reply |
| `APP_OP_RAW_READ_REPLY` | `RawReadReply` | reply |
| `APP_OP_ERROR` | 1-byte `AppErrorCode` | reply, failure |

You will not normally hand-build these frames -- use `app_client.c`
(section 4).

## 4. Write a new client

`tb/app_client.c`/`.h` is the client-side library any real GUI would
also use -- connect, send one request, block for the matching reply.
Study `tb/client_a_config.c` and `tb/client_b_statuspoll.c` first; they
are real, working reference implementations, not toy examples.

Minimal pattern:

```c
#include "app_client.h"

int fd = app_client_connect("/tmp/triggerboard_broker.sock");
if (fd < 0) { /* couldn't connect -- is the broker running? */ }

MachineInfo info;
memset(&info, 0, sizeof(info));
info.watchdog = 1;
info.InspectReady = 1;
info.goldenReady = 1;

uint8_t app_err = 0;
AppClientStatus st = app_client_write_machine_info(fd, &info, &app_err);
if (st == APP_CLIENT_ERR_BOARD) {
    /* app_err is an AppErrorCode -- see app_client_err_str() */
}

ErrorStatus status;
st = app_client_read_error_status(fd, &status, &app_err);
/* status.errorAck, .flap, .syncError, ... -- see register_api.h's ErrorStatus */

app_client_close(fd);
```

Every call blocks for exactly one reply (`AppClientStatus`, `app_client.h`).
`app_client_status_str()`/`app_client_err_str()` give printable strings
for logging, matching what `client_a_config.c`/`client_b_statuspoll.c`
already do.

`app_client_raw_write()`/`app_client_raw_read()` (`APP_OP_RAW_WRITE`/
`_READ`) exist as a debug backdoor for test clients (see `tb/FLOWS.md`
for why) -- **a real GUI client should never call these.**

## 5. Add a new register (host side)

Worked example already in the codebase's history: `REGID_SW_RESET`
(`../phase3_session_context.md` section 18). Steps:

1. Confirm/add the real address in `../firmware/trigger_regs.h` (the one
   source of truth -- see `../firmware/USAGE.md` section 5 for the
   firmware-side half of this).
2. Add a line to `config/register_map.cfg` (`NAME 0xADDRESS`).
3. Add a `RegisterId` entry to `src/app_layer/register_map.h`.
4. Wire it into `src/app_layer/register_api.c`/`.h` -- either as a new
   field on an existing struct (`TriggerGenConfig`/`MachineInfo`/
   `ErrorStatus`) or a new dedicated function, depending on whether it's
   part of an existing bulk operation.
5. If a client needs to reach it directly, add the field to the
   relevant struct in `app_protocol.h` and expose it through
   `app_client.c`/`.h`.

## 6. Add a new command/opcode (host side)

Rare -- most extensions are new registers (section 5), not new opcodes.
Worked example already shipped: `TYPE_RESET_SEQUENCE`/`APP_OP_RESET_SEQUENCE`.
Steps on the host side (firmware-side half in `../firmware/USAGE.md`
section 6):

1. Add a `BrokerStatus broker_*()` wrapper in `src/link_layer/broker.c`/`.h`
   that sends the new `protocol.h` `TYPE_*` and waits for the matching
   reply -- mirrors `broker_reset_sequence()`.
2. If client-facing, add an `AppOpcode` to `app_protocol.h`, a dispatch
   case in `src/app_layer/app_server.c`, and a wrapper in
   `tb/app_client.c`/`.h` (mirrors `app_client_reset_sequence()`).

## 7. Debugging tools

| Tool | Use |
|---|---|
| `src/debug_config.h` | Two switches (`APP_DEBUG_LOG`/`LINK_DEBUG_LOG`) -- flip to 1 and rebuild for verbose per-request tracing to the log file. |
| `tb/` clients | `client_a_config`/`client_b_statuspoll` (real dual-client traffic), `tb_pulse_catcher` (real-silicon pulse assertions), `tb_multiclient`/`tb_silence_timeout` (automated PASS/FAIL). |
| `firmware_check/` | Link-layer resilience testbench (bad CRC/dropped byte/bad SOF/etc.) -- run this after changing anything in `src/link_layer/` or `firmware/protocol.c`/`main.c`. |
| `tb/ILA_SEQUENCES.md` | Step-by-step guide to watching a sequence live on the FPGA's ILA. |

## 8. Where to read more

- `../phase3_session_context.md` -- full design history and every
  decision's rationale.
- `README.md` -- file-by-file reference table + full build command list.
- `tb/FLOWS.md` -- maps real reference-system behavior to which `tb/`
  client actually exercises it.
