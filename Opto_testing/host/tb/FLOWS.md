# Test flow coverage -- what's actually verified, and by what

This is a quick map from real `ethernetClient_2nd_machine.c` behavior to
which `tb/` client exercises it, and an honest list of what still isn't
covered. For the full history of *why* each decision was made, see
`../phase3_session_context.md`. For a step-by-step guide to watching
each sequence live on the ILA (probe names, trigger conditions,
confirmed expected values), see `ILA_SEQUENCES.md`.

## Covered flows

| Real behavior | Exercised by | How |
|---|---|---|
| Config write: pre-clear `start`/`reset`, clear swRstn, bulk-write ~26 fields, hardcoded `prog_tooClose=290`/`progEjectionTailDelay=0`, set swRstn | `client_a_config.c` | Sends `APP_OP_TRIGGER_GEN_CONFIG` every 3s -> `register_api_write_trigger_gen_config()`. No settling-time block after setting swRstn (removed on request -- see `phase3_session_context.md` for why); relies on the 3s cadence between writes instead. |
| MachineInfo write: watchdog/stopOnError/FeederOnOff/slowSpeed/goldenReady/InspectReady/light1/light2/cam lights, preserving `syncError_Reg` | `client_a_config.c` | Sends `APP_OP_MACHINE_INFO` every 3s -> `register_api_write_machine_info()` |
| Status poll: read + decode `ErrorStatus` (feeder/transport/machine/flap/syncError/syncErrorOvp/tooClose/errorAck/eStop/speed/carton_space) | `client_b_statuspoll.c` | Sends `APP_OP_STATUS_REQUEST` every ~500ms -> `register_api_read_error_status()` |
| `syncError_Reg` recompute (OR of `sync_error`/`sync_error_ovp`/`flap`/`tooClose`) | `client_b_statuspoll.c` | Every poll triggers `register_api_refresh_sync_error()`; the `cycle` mode forces each of the 4 bits individually |
| Ack sequence: `stopOnError` clear, `InspectReady`/`goldenReady` pulses, `syncError_Reg`-gated reset + soft-clear | `client_b_statuspoll.c` | Fires automatically on every poll when `errorAck==1` (already true in this sandbox) via `register_api_run_ack_sequence()`; `client_a_config.c` holds `InspectReady`/`goldenReady` at 1 so the pulse branch fires on every poll, continuously; the `cycle`/`cycle-forever` modes drive the reset branch, once or on a repeating loop |
| Individual pulses actually happen in real silicon (not just in the C code's logic) | `tb_pulse_catcher.c` | Automated PASS/FAIL via the sticky pulse-catcher RTL -- `InspectReady`, `goldenReady`, `stopOnError`, `syncError_Reg`, `swRstn` |
| swRstn's own clear/set wrap (config-write side) | `tb_pulse_catcher.c` | `test_swrstn_pulse()` |
| `APP_OP_RAW_READ` | `client_b_statuspoll.c` | `cycle` mode reads back each stimulus write and asserts it matches what was sent, before polling |
| Reset itself (`broker_reset_sequence()`) | `client_b_statuspoll.c` | Exercised internally every time the `cycle` mode's reset branch fires (via `register_api_run_ack_sequence()`) -- see "Accepted, not covered" below for the one path still untested |
| Multi-client: `MAX_CLIENTS` accepted/serviced, one more rejected | `tb_multiclient.c` | `test_max_clients()` -- connects 16 real clients, confirms every one gets a real status reply, confirms a 17th is rejected |
| Multi-client: round-robin fairness | `tb_multiclient.c` | `test_round_robin_fairness()` -- 4 clients hammer the broker concurrently (forked, so truly simultaneous) for 5s; fails if any client is starved or one gets 3x+ the replies of another |
| Multi-client: malformed-frame resync | `tb_multiclient.c` | `test_malformed_frame_resync()` -- sends 5 garbage bytes with no valid frame start, then a real request right behind it on the same connection, confirms the broker discards the garbage and still replies |
| Firmware's silence-timeout safety reset | `tb_silence_timeout.c` | Writes a known non-zero baseline, sleeps threshold+margin seconds in total silence, confirms `MACHINE_STATUS_OUT`/`CAM1_LIGHT`/`CAM2_LIGHT`/`CAM3_LIGHT` all read back zero. Must run alone -- any other client's traffic resets firmware's timer. |

## Accepted, not covered -- decided on purpose

| What's missing | Why it's accepted |
|---|---|
| `APP_OP_RESET_SEQUENCE`, called directly by a client (not via the ack sequence) | The library function `app_client_reset_sequence()` exists but nothing calls it. The underlying mechanism (`broker_reset_sequence()`) is already exercised via the ack sequence's internal call, so this would only test the socket opcode's plumbing, not new reset behavior -- low value, decided not worth a dedicated test client. |

## Running it

`tb_pulse_catcher` talks directly to the FTDI link itself (bypasses the
broker daemon and Unix socket entirely) -- it cannot run while
`triggerboard_broker` is also running, since both would try to claim the
same USB device exclusively. Stop the broker first, run
`tb_pulse_catcher` alone, then restart the broker for everything else.

```
make run-pulse-catcher     # run WITHOUT the broker running (see above)

make run                   # start the broker, for everything below
make run-client-a          # config/control traffic -- holds InspectReady/goldenReady at 1
make run-client-b          # status polling (add "cycle" to sweep every fault type once,
                            # or "cycle-forever" to repeat that sweep continuously)
make run-multiclient       # automated MAX_CLIENTS/fairness/resync assertions
make run-silence-timeout   # automated safety-reset assertion -- run this one alone, nothing else talking to the broker
```

**For ILA verification specifically:** run `client_a_config` (unmodified
baseline) + `client_b_statuspoll <sock> cycle-forever` together and
leave them running. Between the two, every register-level sequence
except the silence-timeout reset (config write, MachineInfo write, ack
pulses, fault injection -> `syncError_Reg` -> reset) happens
continuously, on a repeating loop -- arm any ILA trigger at any time and
it will fire within a few seconds, no manual per-sequence setup needed.
