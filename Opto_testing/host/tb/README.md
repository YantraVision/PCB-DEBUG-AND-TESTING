# `tb/` -- test clients

Test clients and automated testbenches for `phase3/host`/`phase3/firmware`,
compiled into separate binaries by `../Makefile`, linking against `../src/`.
For the design rationale behind each one, see `../../phase3_session_context.md`.
For a behavior-coverage map (which client exercises which real-system
behavior), see `FLOWS.md`. For live hardware/ILA probing, see
`ILA_SEQUENCES.md`.

## Files

| File | Role |
|---|---|
| `app_client.c` / `app_client.h` | Client-side library for the `app_protocol.h` wire format: connect, send a request, wait for the matching reply. Used by every test client below. Includes `app_client_raw_write()`/`app_client_raw_read()`, the debug backdoor -- not something a real GUI client should ever call. |
| `client_a_config.c` | "Client A" -- writes `TriggerGenConfig`/`MachineInfo` on a slow, occasional (3s) cadence, same baseline values every cycle. Holds `InspectReady`/`goldenReady` at 1 so Client B's ack sequence has something to pulse on every poll, continuously. |
| `client_b_statuspoll.c` | "Client B" -- polls `APP_OP_STATUS_REQUEST` on a fast (~500ms) cadence and prints the reply. Meant to run alongside Client A against one real broker. Optional opt-in fault injection: pass `sysagg_hex [agg1_hex]` to write the stimulus GPIOs (via the raw-write backdoor) once before polling; pass `cycle` to sweep all 4 fault scenarios (`sync_error`/`sync_error_ovp`/`flap`/`tooClose`) once; or pass `cycle-forever` to repeat that sweep continuously, for real-hardware ILA verification where any trigger can be armed at any time. No args = pure poller. |
| `tb_pulse_catcher.c` | Automated hardware test against `project_1/rtl/pulse_catcher.v` (test-only RTL, sticky-bit latch for a transient pulse) -- turns "did the 100ms InspectReady/goldenReady pulse or the swRstn clear/set actually happen" into a plain register read, i.e. real PASS/FAIL assertions instead of reading an ILA waveform by eye. Talks directly to the FTDI link (bypasses the broker daemon). |
| `tb_multiclient.c` | Automated PASS/FAIL: `MAX_CLIENTS` (16) all accepted/serviced and a 17th rejected; round-robin fairness across 4 concurrent (forked) clients; a malformed frame is discarded and the connection resyncs. Socket-only, talks to a running broker, no direct hardware dependency. |
| `tb_silence_timeout.c` | Automated PASS/FAIL for firmware's silence-timeout safety reset: writes a non-zero baseline, sleeps threshold+margin seconds in total silence, confirms `MACHINE_STATUS_OUT`/cam lights read back zero. Must be run alone -- any other client's traffic resets the timer. |
| `ILA_SEQUENCES.md` | Step-by-step guide to watching each register-level sequence live on `system_ila_0` -- probe net names, trigger conditions, and confirmed expected values for every sequence. |
| `FLOWS.md` | Maps every real `ethernetClient_2nd_machine.c` behavior to which client above actually exercises it, plus an honest list of what still isn't covered. |

(The link-layer resilience testbench, `tb_protocol_resilience.c`, lives
in `../firmware_check/` instead of here -- it's a standalone build with
its own `Makefile`, deliberately separate. See that directory's own
section below.)

## Testing flow

Three of these talk directly to the FTDI/UART link and **cannot run at
the same time as the broker daemon** (both would try to claim the same
USB device exclusively). The rest talk to the broker over its Unix
socket and **need the broker running**. One (`tb_silence_timeout`) needs
to run with **no other client traffic at all**, or its own test subject
-- the silence timer -- never actually goes silent.

| Command | Needs broker running? | What it actually verifies |
|---|---|---|
| `make run-pulse-catcher` | **No** -- stop the broker first | `InspectReady`/`goldenReady`/`stopOnError`/`syncError_Reg`/`swRstn` pulses genuinely happen in real silicon, not just in the C code's logic. |
| `cd ../firmware_check && make run` | **No** -- stop the broker (and Client A/B) first | The wire protocol itself survives real corruption on the *current* firmware: bad CRC, dropped byte, corrupted SOF, unknown TYPE, bad address mid bulk-write, duplicate write, duplicate `TYPE_RESET_SEQUENCE`. |
| `make run` (in its own terminal, left running) | -- (this *is* the broker) | Starts `triggerboard_broker` -- required before any of the commands below. |
| `make run-client-a` + `make run-client-b` (together, separate terminals) | Yes | Real dual-client traffic: config/control writes + status polling/ack sequence, continuously -- the setup to use for live ILA verification (`ILA_SEQUENCES.md`). Add `cycle`/`cycle-forever` to Client B's args to also sweep fault-injection scenarios. |
| `make run-multiclient` | Yes | `MAX_CLIENTS` accept/reject, round-robin fairness, malformed-frame resync -- socket/app-layer behavior, no hardware dependency beyond a running broker. |
| `make run-silence-timeout` | Yes, but **run it alone** -- stop Client A/B and `tb_multiclient` first | Firmware's silence-timeout safety reset actually fires and zeros the right registers after real, sustained silence. |

**A reasonable order to exercise everything once** (all commands run from
`host/`, since that's where the Makefile targets live):

```
make                          # builds the broker + every tb/ client
(cd firmware_check && make)   # separate build for the resilience testbench

# 1. Hardware-direct tests -- broker NOT running yet:
make run-pulse-catcher
(cd firmware_check && make run)

# 2. Start the broker, then everything that talks over the socket:
make run &                    # leave running (own terminal in practice)
make run-multiclient
make run-silence-timeout      # run alone -- stop anything else talking to the broker first

# 3. Real traffic + optional live ILA verification:
make run-client-a &
tb/client_b_statuspoll cycle-forever
```
