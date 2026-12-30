# ILA verification -- every sequence, probe names, expected values

A step-by-step reference for manually watching each register-level
sequence on `system_ila_0`, confirmed live against real hardware this
session. Meant to be self-contained -- everything needed to reproduce
and validate each check yourself is here.

Probe net names were parsed directly from `project_1.srcs/sources_1/bd/
design_1/design_1.bd`'s JSON, not recalled from memory -- `SW_RESET`
(probe56) was cross-checked two independent ways (the ILA's own slice
plus the pulse-catcher's separate tap on the same net).

## Before you start -- 3 techniques used throughout

**1. Bit numbering.** bit0 is the least-significant bit (rightmost),
counting upward: bit0, bit1, bit2 ... So "bit6" is the 7th bit from the
right.

**2. Triggering one bit inside a wide, un-sliced probe.** Some probes
(`START`, `EXT_SOFT_RESET`, and any `YV_GPIO_2_0/out_N` connected
directly, without going through an `ila_slice`) show up as a full
32-bit bus in Vivado, not a single boolean -- there's no simple
rising/falling dropdown for these. Instead: set the probe's radix to
**binary**, then type an `R`/`F`/`X` pattern in the Value field --
`X` = don't care, `R`/`F` = trigger on that bit's rising/falling edge.
Since these fields hold a plain 0/1, the value lives in bit 0 (the
rightmost character), e.g. for a falling edge:
```
XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXF
```
(31 `X`s then `F` in the last position.) Probes that already go through
an `ila_slice` (most of the ones listed below) are narrower and usually
offer a plain edge dropdown directly.

**3. Combining two conditions with AND.** Useful when two different
events produce the *same* edge on the *same* signal and you need to
tell them apart (see sequence 4). AND only fires when both conditions
are true in the *same* clock cycle -- so it works for combining an edge
on one probe with a stable *level* on another (e.g. "`START` falls AND
`SW_RESET` is currently 1"), but it does **not** help combine two edges
that happen far apart in time (see the depth limitation below) -- both
sides of an AND must be true simultaneously, in the same cycle.

## Hard limitation -- 1024-sample buffer, BRAM already at 100%

`system_ila_0` uses the IP's default depth (1024 samples), and this
device (`xc7a35tftg256-1`) has zero spare Block RAM (confirmed twice,
independently, in the post-implementation utilization report -- 48
`RAMB36E1` + 4 `RAMB18E1` = 50/50 tiles, 100.00%). At the design's 50MHz
clock, 1024 samples spans only ~20.5 microseconds of real time.

Anything that involves **separate UART transactions** (a fresh
`send`+`recv` round-trip per register write, each costing real
FTDI/USB latency -- likely 1-16ms) will *not* fit inside one capture
window alongside another separate transaction. Anything that's
**firmware-internal** (multiple register writes issued back-to-back by
firmware with no UART wait in between, like the 4-step reset burst)
*will* fit. When a sequence spans multiple separate transactions, the
fix is always the same: trigger on each signal individually, in its own
capture, rather than trying to catch the whole thing in one window. No
combination of AND/OR trigger logic changes how much real time the
buffer can span -- only capacity does that, and there is none spare here.

For proving a *specific instance* connects end-to-end across a gap this
size (e.g. "this exact fault injection caused that exact reset"), the
ILA is the wrong tool -- use the log file instead (`APP_DEBUG_LOG`/
`LINK_DEBUG_LOG` in `host/src/debug_config.h`, both to 1, then read
`triggerboard_broker.log` -- every entry is timestamped and has no
depth limit).

---

## Sequence 1 -- Config write

**What:** `register_api_write_trigger_gen_config()` -- quiesce
(`SW_RESET`/`START`/`EXT_SOFT_RESET` forced), bulk-write ~34 fields in
one transaction, `SW_RESET` set again.

**Setup:** `./tb/client_a_config` (writes every ~3s).

**Trigger:** `ila_slice_YV_GPIO_2_0_out_30_Dout` (`SW_RESET`) -- falling edge.

**Observe and confirmed values:**

| Register | Net | Expected | Confirmed |
|---|---|---|---|
| `SW_RESET` | `ila_slice_YV_GPIO_2_0_out_30_Dout` | 0 -> 1 across capture | yes |
| `START` | `YV_GPIO_2_0_out_2` | 0 -> 1, rises *while `SW_RESET` still 0* | yes |
| `EXT_SOFT_RESET` | `YV_GPIO_2_0_out_1` | 0 (constant -- Client A always sends `reset=0`, no edge to catch, check live value) | yes |
| `PROG_DEB_COUNT` | `YV_GPIO_2_0_out_4` | 100 | yes |
| `FLAP_THRESHOLD_POS` | `ila_slice_gpio_41200000_gpio_io_o_Dout` | 100 | yes |
| `PROG_TOO_CLOSE` | `ila_slice_gpio_41330000_gpio_io_o_Dout` | 290 (hardcoded constant) | yes |

**Bulk-write field reference (live-check any of these against `client_a_config.c`'s baseline, no trigger needed):**

| Register | Net | Expected |
|---|---|---|
| `PROG_DIR` | `YV_GPIO_2_0_out_3` | 0 |
| `PROG_DIST_PROX2CAM1` | `YV_GPIO_2_0_out_5` | 500 |
| `PROG_DIST_PROX2CAM2` | `YV_GPIO_2_0_out_6` | 600 |
| `PROG_DIST_PROX2CAM3` | `YV_GPIO_2_0_out_7` | 700 |
| `PROG_HT_CAM1` | `YV_GPIO_2_0_out_8` | 300 |
| `PROG_HT_CAM2` | `YV_GPIO_2_0_out_9` | 300 |
| `PROG_HT_CAM3` | `YV_GPIO_2_0_out_10` | 300 |
| `PROG_WR_IGNORE_COUNT` | `YV_GPIO_2_0_out_11` | 5 |
| `PROG_AVG_NUM` | `YV_GPIO_2_0_out_20` | 4 |
| `PROG_WR_IGNORE_COUNT_CAM1/2/3` | `YV_GPIO_2_0_out_21/22/23` | 5 |
| `PROG_TOLERANCE_E2E` | `YV_GPIO_2_0_out_19` | 50 |
| `PROG_DIST_PROX2EJECTOR` | `ila_slice_YV_GPIO_2_0_out_14_Dout` | 400 |
| `PROG_GUARD_BAND` | `ila_slice_YV_GPIO_2_0_out_15_Dout` | 20 |
| `PROG_DIST_PROX2PROX_E2E` | `ila_slice_YV_GPIO_2_0_out_18_Dout` | 200 |
| `FLAP_THRESHOLD_NEG` | `gpio_41200000/gpio2_io_o` | 100 |
| `PROG_EJECTION_TAIL_DELAY` | `gpio_412D0000/gpio_io_o` | 0 (hardcoded) |

Everything else in the bulk write is 0 in Client A's baseline (inert
fields, or genuinely zero-value fields) -- not individually interesting
to check.

---

## Sequence 2 -- MachineInfo write

**What:** `register_api_write_machine_info()` -- bit-packed status word
+ 3 cam lights, `syncError_Reg` (bit4) preserved via read-modify-write.

**Setup:** `./tb/client_a_config` (writes every ~3s, alternating with
sequence 1).

**Trigger:** `ila_slice_gpio_41270000_gpio_io_o_Dout` (`MACHINE_STATUS_OUT`) -- any transition.

**Bit layout** (bit8 -> bit0): `light2 . light1 . InspectReady . goldenReady . syncError_Reg . slowSpeed . FeederOnOff . stopOnError . watchdog`

**Confirmed:** register settles to **101** (`watchdog`=1 + `FeederOnOff`=4 +
`goldenReady`=32 + `InspectReady`=64 -- this baseline includes
`InspectReady`/`goldenReady` held at 1, added specifically to make
sequence 3 continuously testable; see `client_a_config.c`). bit4
(`syncError_Reg`) untouched by this write -- confirmed not to change
when watching this specific transition. `CAM1_LIGHT`/`CAM2_LIGHT`/
`CAM3_LIGHT` (`ila_slice_gpio_412E0000_gpio_io_o_Dout` /
`ila_slice_gpio_412F0000_gpio_io_o_Dout` / `ila_slice_gpio_412F0000_gpio2_io_o_Dout`)
all read 0.

---

## Sequence 3 -- Ack sequence pulses

**What:** `register_api_run_ack_sequence()` -- `InspectReady`/
`goldenReady` pulses (100ms dip each), fires on every poll since
`errorAck` reads as 1 constantly in this sandbox (no real trigger-gen
sensors) and Client A holds both bits at 1.

**Setup:** `./tb/client_a_config` + `./tb/client_b_statuspoll <sock>` (plain poll, no extra args needed).

**Trigger:** `ila_slice_gpio_41270000_gpio_io_o_Dout` (`MACHINE_STATUS_OUT`), binary radix.

| Bit | Pattern | Confirmed transition |
|---|---|---|
| bit6 (`InspectReady`) falling | `XXFXXXXXX` | 101 -> 37 (101 - 64) |
| bit6 (`InspectReady`) rising | `XXRXXXXXX` | 37 -> 101 |
| bit5 (`goldenReady`) falling | `XXXFXXXXX` | 101 -> 69 (101 - 32) |
| bit5 (`goldenReady`) rising | `XXXRXXXXX` | 69 -> 101 |

(Patterns shown for a 9-bit sliced probe, bit8 leftmost to bit0
rightmost -- adjust `X` count if your probe's actual width differs.)

`goldenReady`'s dip happens *after* `InspectReady`'s fully completes
(sequential in code, not simultaneous) -- that's why the expected value
is 69, not 5 (5 would mean both bits down at once, which doesn't happen
here). Each pair needs its own capture -- fires every ~500ms (Client
B's poll cadence).

---

## Sequence 4 -- Reset burst

**What:** firmware's `handle_reset_sequence()` -- `START=0,
EXT_SOFT_RESET=0, EXT_SOFT_RESET=1, START=1`, fired by
`broker_reset_sequence()` when the ack sequence's `syncError_Reg`
branch triggers. All 4 writes are firmware-internal, back-to-back --
this is the one multi-step sequence that *does* fit in one capture.

**Setup:** `./tb/client_a_config` + `./tb/client_b_statuspoll <sock> cycle-forever`.

**Problem:** `START` also falls during Client A's own config write
(sequence 1) -- a plain "`START` falling" trigger can't tell the two
apart.

**Fix -- combine two conditions with AND:**
- `START` (`YV_GPIO_2_0_out_2`) -- falling edge (bit0 `F`/`X` pattern)
- `SW_RESET` (`ila_slice_YV_GPIO_2_0_out_30_Dout`) -- value == 1

**How to tell which one you caught, after the fact (if you didn't set
up the AND):** check `SW_RESET`'s value in the capture --
- `SW_RESET == 0` -> this is Client A's config write (it clears
  `SW_RESET` *before* touching `START`).
- `SW_RESET == 1` (unaffected throughout) -> this is the real reset
  burst (`broker_reset_sequence()` never touches `SW_RESET` at all).

**Confirmed, with the AND trigger:** `START` falls (trigger) ->
`EXT_SOFT_RESET` 0 -> 1 -> `START` rises back to 1 -- matches
`handle_reset_sequence()` exactly. `MACHINE_STATUS_OUT` stayed at 101
throughout this specific window (bit4 already cleared in the
*preceding*, separate transaction before this burst even started).

---

## Sequence 5 -- Fault injection -> reset (full chain)

**What:** raw stimulus write -> next poll's `register_api_refresh_sync_error()`
sets `syncError_Reg` -> `register_api_run_ack_sequence()` clears it and
fires the reset. Each link already covered individually above (sequence
2's write path proves the stimulus write mechanism; sequence 3/4 prove
the ack sequence and reset). This section is just the one remaining
link: the raw stimulus register itself.

**Setup:** `./tb/client_a_config` + `./tb/client_b_statuspoll <sock> cycle-forever`.

**Trigger:** `ila_slice_gpio_41270000_gpio2_io_i_Dout` (`SYSTEM_STATUS_AGGREGATE`) -- value `!= 0`.

**Confirmed:** value = 1 (`sync_error` scenario's stimulus, bit0) landed
correctly. Covers 3 of `FAULT_SCENARIOS`' 4 entries (`sync_error`=bit0,
`sync_error_ovp`=bit1, `flap`=bit4); `tooClose` uses a different
register (`STATUS_AGGREGATE1`, address `0x43C00100`), not this one.

**Important caveat, do not overstate this:** the pieces above were each
verified in **separate captures**, not one continuous single-instance
trace -- the total gap (stimulus write -> next poll -> 2x 100ms pulse
sleeps in the ack sequence -> reset) is far beyond what 1024 samples can
span. This gives strong composite confidence (every individual
mechanism confirmed working, and the source code guarantees they're
called unconditionally in sequence for every poll) but is not the same
as watching one specific fault-to-reset instance happen live in a
single waveform. For that level of proof, use the timestamped log file
instead (see the limitation section above).

---

## Sequence 6 -- Silence-timeout safety reset

**What:** firmware's `idle_housekeeping.c` zeroes `MACHINE_STATUS_OUT` +
all 3 cam lights after ~30s (live-read threshold) of total UART
silence.

**Already confirmed automatically:** `tb_silence_timeout` -- 10/10
checks pass (writes a known non-zero baseline, sleeps threshold+5s,
confirms all 4 registers read back zero).

**To watch live on the scope instead (optional, not yet done this
session):**
1. Stop Client A and Client B both -- any traffic at all resets the
   firmware's timer.
2. Run `./tb/tb_silence_timeout` alone.
3. Trigger: `ila_slice_gpio_41270000_gpio_io_o_Dout` (`MACHINE_STATUS_OUT`)
   -- value match `== 0` (this is a timeout, not an edge -- arm before
   the wait starts).
4. Fires once, at the end of the threshold+margin wait.

---

## Full probe reference (every probe used above, plus the rest)

| Register | Net |
|---|---|
| `EXT_SOFT_RESET` | `YV_GPIO_2_0_out_1` |
| `START` | `YV_GPIO_2_0_out_2` |
| `PROG_DIR` | `YV_GPIO_2_0_out_3` |
| `PROG_DEB_COUNT` | `YV_GPIO_2_0_out_4` |
| `PROG_DIST_PROX2CAM1` | `YV_GPIO_2_0_out_5` |
| `PROG_DIST_PROX2CAM2` | `YV_GPIO_2_0_out_6` |
| `PROG_DIST_PROX2CAM3` | `YV_GPIO_2_0_out_7` |
| `PROG_HT_CAM1` | `YV_GPIO_2_0_out_8` |
| `PROG_HT_CAM2` | `YV_GPIO_2_0_out_9` |
| `PROG_HT_CAM3` | `YV_GPIO_2_0_out_10` |
| `PROG_WR_IGNORE_COUNT` | `YV_GPIO_2_0_out_11` |
| `PROG_TOLERANCE_E2E` | `YV_GPIO_2_0_out_19` |
| `PROG_AVG_NUM` | `YV_GPIO_2_0_out_20` |
| `PROG_WR_IGNORE_COUNT_CAM1` | `YV_GPIO_2_0_out_21` |
| `PROG_WR_IGNORE_COUNT_CAM2` | `YV_GPIO_2_0_out_22` |
| `PROG_WR_IGNORE_COUNT_CAM3` | `YV_GPIO_2_0_out_23` |
| `PROG_PROX_COUNT` | `YV_GPIO_2_0_out_27` |
| `FLAP_THRESHOLD_POS` | `ila_slice_gpio_41200000_gpio_io_o_Dout` |
| `FLAP_THRESHOLD_NEG` | `gpio_41200000/gpio2_io_o` |
| `MACHINE_STATUS_OUT` | `ila_slice_gpio_41270000_gpio_io_o_Dout` |
| `SYSTEM_STATUS_AGGREGATE` | `ila_slice_gpio_41270000_gpio2_io_i_Dout` |
| `PROG_EJECTION_TAIL_DELAY` | `gpio_412D0000/gpio_io_o` |
| `CAM1_LIGHT` | `ila_slice_gpio_412E0000_gpio_io_o_Dout` |
| `CAM2_LIGHT` | `ila_slice_gpio_412F0000_gpio_io_o_Dout` |
| `CAM3_LIGHT` | `ila_slice_gpio_412F0000_gpio2_io_o_Dout` |
| `HYBRID_MODE_EN` | `gpio_41310000/gpio_io_o` |
| `PROG_TOO_CLOSE` | `ila_slice_gpio_41330000_gpio_io_o_Dout` |
| `PROG_DEFAULT_FLAP_POS` | `ila_slice_YV_GPIO_2_0_out_12_Dout` |
| `PROG_AMP` (inert) | `ila_slice_YV_GPIO_2_0_out_13_Dout` |
| `PROG_DIST_PROX2EJECTOR` | `ila_slice_YV_GPIO_2_0_out_14_Dout` |
| `PROG_GUARD_BAND` | `ila_slice_YV_GPIO_2_0_out_15_Dout` |
| `PROG_CAPTURE_CONFIG` | `ila_slice_YV_GPIO_2_0_out_16_Dout` |
| `PROG_SENSOR_INPUT_INV` | `ila_slice_YV_GPIO_2_0_out_17_Dout` |
| `PROG_DIST_PROX2PROX_E2E` | `ila_slice_YV_GPIO_2_0_out_18_Dout` |
| `PROG_FACTOR_CAM1/2/3` (inert) | `ila_slice_YV_GPIO_2_0_out_24/25/26_Dout` |
| `PROG_ENCODER_COUNT` | `ila_slice_YV_GPIO_2_0_out_28_Dout` |
| `PROG_GEN_CTRL` | `ila_slice_YV_GPIO_2_0_out_29_Dout` |
| `SW_RESET` (swRstn) | `ila_slice_YV_GPIO_2_0_out_30_Dout` |
| `STATUS_AGGREGATE1` (bit8 `tooClose`) | `ila_slice_YV_GPIO_2_0_in_1_Dout` |
| `CARTON_GAP` (raw, unscaled) | `ila_slice_YV_GPIO_2_0_in_16_Dout` |
| `ENCODER_CNT_PER_SEC` (raw, unscaled) | `ila_slice_YV_GPIO_2_0_in_17_Dout` |
| `MACHINE_STATUS_AGGREGATE` | `ila_slice_YV_GPIO_2_0_in_30_Dout` |

These 4 use the `YV_GPIO_2_0` register file's `in_N` ports (not
`out_N`) -- correct, since these are values the host *reads*, not
writes. None of the last 4 have been individually exercised via the ILA
this session (only through the automated test suite and the socket
protocol) -- if you check one, `STATUS_AGGREGATE1`'s `tooClose` bit
(bit8) is the most relevant, since it completes the one `FAULT_SCENARIOS`
entry not covered by `SYSTEM_STATUS_AGGREGATE` in sequence 5.
