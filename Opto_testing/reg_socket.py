#!/usr/bin/env python3
"""
reg_socket.py -- read / write one trigger-board register by address or name, like
`sudo devmem`, through the ALREADY-RUNNING triggerboard_broker daemon's Unix socket
(APP_OP_RAW_WRITE / APP_OP_RAW_READ debug backdoor -- same transport as
pwm_duty_socket.py). No root needed, the broker keeps running.

Usage:
    python3 reg_socket.py r 0x43C001E0                 read (address or name)
    python3 reg_socket.py r REG_SEQ_STATUS 0x413B0000  read several
    python3 reg_socket.py w 0x413C0000 1               write, then read back
    python3 reg_socket.py w REG_START 1 --yes          risky register: no prompt
    python3 reg_socket.py list [text]                  known registers (filter by text)
    python3 reg_socket.py r 0x41370000 --force         address not in the table

Safety (neither the broker nor the firmware checks addresses, so this script does):
  * READ-ONLY registers (status, counters, readouts): writes are refused. The FPGA would
    accept and ignore them, so a write would look like it worked when it didn't.
  * Risky registers (reset, start, relay / reset outputs, marked ! in `list`): a write asks
    for confirmation, or pass --yes.
  * Addresses not in the table: refused unless --force (an unmapped address gives an AXI
    fault; the firmware recovers and the broker returns an error).
  * YV_GPIO input CTRL words (data address + 4) are clear-on-read: refused unless --force.
  * After every write the register is read back and compared (OK / MISMATCH). 1-bit
    channels only keep bit 0.

Register list: REGISTER_ACCESS.md / firmware/src/trigger_regs.h (flap_seq_v2 bitfile).
Registers added after 749b655 read 0 / fault on older bitfiles.

Requires: triggerboard_broker already running (host/: `make run`).
"""

import argparse
import socket
import sys

# App-layer socket wire format -- same as pwm_duty_socket.py
# (host/src/app_layer/app_protocol.h, tb/app_client.c).
DEFAULT_SOCKET_PATH = "/tmp/triggerboard_broker.sock"

APP_FRAME_START = 0xAA

APP_OP_RAW_WRITE = 0x04
APP_OP_RAW_READ = 0x05
APP_OP_WRITE_ACK = 0x81
APP_OP_RAW_READ_REPLY = 0x88
APP_OP_ERROR = 0xC1
APP_ERR_NAMES = {1: "link down", 2: "board rejected (AXI fault?)", 3: "bad frame"}

RO, RW = "RO", "RW"

# (address, name, access, risky, bits, note) -- REGISTER_ACCESS.md, trigger_regs.h.
# bits = stored width for AXI GPIO channels when it is less than 32 (readback compare).
REGISTERS = [
    # ---- YV_GPIO_2 outputs (config), out_N at 0x43C00010 + (N-1)*8 ----
    (0x43C00010, "REG_EXT_SOFT_RESET",          RW, True,  32, "trigger-gen reset (active low): 0 = reset"),
    (0x43C00018, "REG_START",                   RW, True,  32, "trigger-gen start"),
    (0x43C00020, "REG_PROG_DIR",                RW, False, 32, ""),
    (0x43C00028, "REG_PROG_DEB_COUNT",          RW, False, 32, ""),
    (0x43C00030, "REG_PROG_DIST_PROX2CAM1",     RW, False, 32, ""),
    (0x43C00038, "REG_PROG_DIST_PROX2CAM2",     RW, False, 32, ""),
    (0x43C00040, "REG_PROG_DIST_PROX2CAM3",     RW, False, 32, ""),
    (0x43C00048, "REG_PROG_HT_CAM1",            RW, False, 32, ""),
    (0x43C00050, "REG_PROG_HT_CAM2",            RW, False, 32, ""),
    (0x43C00058, "REG_PROG_HT_CAM3",            RW, False, 32, ""),
    (0x43C00060, "REG_PROG_WR_IGNORE_COUNT",    RW, False, 32, ""),
    (0x43C00068, "REG_PROG_DEFAULT_FLAP_POS",   RW, False, 32, ""),
    (0x43C00070, "REG_PROG_AMP",                RW, False, 32, "inert"),
    (0x43C00078, "REG_PROG_DIST_PROX2EJECTOR",  RW, False, 32, ""),
    (0x43C00080, "REG_PROG_GUARD_BAND",         RW, False, 32, ""),
    (0x43C00088, "REG_PROG_CAPTURE_CONFIG",     RW, False, 32, ""),
    (0x43C00090, "REG_PROG_SENSOR_INPUT_INV",   RW, False, 32, "inversion bits"),
    (0x43C00098, "REG_PROG_DIST_PROX2PROX_E2E", RW, False, 32, ""),
    (0x43C000A0, "REG_PROG_TOLERANCE_E2E",      RW, False, 32, ""),
    (0x43C000A8, "REG_PROG_AVG_NUM",            RW, False, 32, ""),
    (0x43C000B0, "REG_PROG_WR_IGNORE_COUNT_CAM1", RW, False, 32, ""),
    (0x43C000B8, "REG_PROG_WR_IGNORE_COUNT_CAM2", RW, False, 32, ""),
    (0x43C000C0, "REG_PROG_WR_IGNORE_COUNT_CAM3", RW, False, 32, ""),
    (0x43C000C8, "REG_PROG_FACTOR_CAM1",        RW, False, 32, "inert"),
    (0x43C000D0, "REG_PROG_FACTOR_CAM2",        RW, False, 32, "inert"),
    (0x43C000D8, "REG_PROG_FACTOR_CAM3",        RW, False, 32, "inert"),
    (0x43C000E0, "REG_PROG_PROX_COUNT",         RW, False, 32, ""),
    (0x43C000E8, "REG_PROG_ENCODER_COUNT",      RW, False, 32, ""),
    (0x43C000F0, "REG_PROG_GEN_CTRL",           RW, False, 32, ""),
    (0x43C000F8, "REG_SW_RESET",                RW, True,  32, "trigger-gen soft reset (swRstn): 0 = reset"),
    # ---- YV_GPIO_2 inputs (status / counters), in_N at 0x43C00100 + (N-1)*8 ----
    (0x43C00100, "REG_STATUS_AGGREGATE1",       RO, False, 32, ""),
    (0x43C00108, "REG_FAULT_EJECTION_COUNTER",  RO, False, 32, ""),
    (0x43C00110, "REG_DEFAULT_EJECTION_COUNTER", RO, False, 32, ""),
    (0x43C00118, "REG_NO_EJECTION_COUNTER",     RO, False, 32, ""),
    (0x43C00120, "REG_INPUT_PW_COUNT_MIN",      RO, False, 32, ""),
    (0x43C00128, "REG_INPUT_PW_COUNT_AVG",      RO, False, 32, ""),
    (0x43C00130, "REG_INPUT_PW_COUNT_MAX",      RO, False, 32, ""),
    (0x43C00138, "REG_OUTPUT_PW_COUNT_MIN",     RO, False, 32, ""),
    (0x43C00140, "REG_OUTPUT_PW_COUNT_AVG",     RO, False, 32, ""),
    (0x43C00148, "REG_OUTPUT_PW_COUNT_MAX",     RO, False, 32, ""),
    (0x43C00150, "REG_PROX_EDGE2EDGE_COUNT",    RO, False, 32, ""),
    (0x43C00158, "REG_FRAME_ENABLE_PW_COUNT",   RO, False, 32, ""),
    (0x43C00160, "REG_STATUS_AGGREGATE13",      RO, False, 32, ""),
    (0x43C00168, "REG_PROXIMITY_EVENT_COUNT",   RO, False, 32, ""),
    (0x43C00170, "REG_CARTON_BODY_LENGTH",      RO, False, 32, "in_15, encoder counts"),
    (0x43C00178, "REG_CARTON_GAP",              RO, False, 32, ""),
    (0x43C00180, "REG_ENCODER_CNT_PER_SEC",     RO, False, 32, ""),
    (0x43C00188, "REG_TRIGGER_DEB_DELAYED_IN_OUT", RO, False, 32, ""),
    (0x43C00190, "REG_FRAME_ENABLE_CAM1_COUNTER", RO, False, 32, ""),
    (0x43C00198, "REG_FRAME_ENABLE_CAM2_COUNTER", RO, False, 32, ""),
    (0x43C001A0, "REG_FRAME_ENABLE_CAM3_COUNTER", RO, False, 32, ""),
    (0x43C001A8, "REG_DBG_ENDPROXY_IGNORED_EDGE_CNT", RO, False, 32, ""),
    (0x43C001B0, "REG_DBG_ENDPROXY_VALID_EVENT_CNT", RO, False, 32, ""),
    (0x43C001B8, "REG_FILTERED_PROX_CAM1_COUNTER", RO, False, 32, ""),
    (0x43C001C0, "REG_GPIO_EVENT_COUNTER",      RO, False, 32, "camera verdicts"),
    (0x43C001C8, "REG_GPIO_GOOD_COUNTER",       RO, False, 32, ""),
    (0x43C001D0, "REG_GPIO_BAD_COUNTER",        RO, False, 32, ""),
    (0x43C001D8, "REG_CARTON_GAP_RAW",          RO, False, 32, "in_28, encoder counts"),
    (0x43C001E0, "REG_SEQ_STATUS",              RO, False, 32, "in_29 flap sequencer status"),
    (0x43C001E8, "REG_MACHINE_STATUS_AGGREGATE", RO, False, 32, ""),
    # ---- AXI GPIO input channels ----
    (0x41250008, "REG_RESETN_GPIO",             RO, False, 32, "axi_gpio_1 ch2"),
    (0x41270008, "REG_SYSTEM_STATUS_AGGREGATE", RO, False, 32, "axi_gpio_3 ch2, error / input bits"),
    (0x41280000, "REG_FLAP_COUNT_P",            RO, False, 32, "flap move time, clocks"),
    (0x41280008, "REG_FLAP_COUNT_N",            RO, False, 32, "flap move time, clocks"),
    (0x412C0000, "REG_DEBUG_COUNT_POS",         RO, False, 32, ""),
    (0x412C0008, "REG_DEBUG_COUNT_NEG",         RO, False, 32, ""),
    (0x41320008, "REG_ENCODER_ERROR",           RO, False, 1,  "axi_gpio_13 ch2"),
    (0x413B0000, "REG_SEQ_RD1",                 RO, False, 32, "period8 / decidedAhead"),
    (0x413B0008, "REG_SEQ_RD2",                 RO, False, 32, "flapHitCnt / goodMargin"),
    # ---- AXI GPIO output channels ----
    (0x41200000, "REG_FLAP_THRESHOLD_POS",      RW, False, 32, ""),
    (0x41200008, "REG_FLAP_THRESHOLD_NEG",      RW, False, 32, ""),
    (0x41250000, "REG_FRAME_HEIGHT_PROX_SPACING", RW, False, 32, ""),
    (0x41260000, "REG_SLIDE_COUNT",             RW, False, 32, ""),
    (0x41260008, "REG_CARTON_OR_LABEL",         RW, False, 32, ""),
    (0x41270000, "REG_MACHINE_STATUS_OUT",      RW, True,  32, "relay pins; cleared by silence timeout"),
    (0x41290000, "REG_PULSE_COUNTER_MONITOR",   RW, False, 32, ""),
    (0x412A0000, "REG_ENC_MAX_TIME_OUT",        RW, False, 32, ""),
    (0x412B0000, "REG_PROX_SPACE_TIMEOUT",      RW, False, 32, ""),
    (0x412D0000, "REG_PROG_EJECTION_TAIL_DELAY", RW, False, 32, "end-prox delay (EPD)"),
    (0x412D0008, "REG_E2E_RSTN",                RW, True,  1,  "e2e reset (1 = run)"),
    (0x412E0000, "REG_CAM1_LIGHT",              RW, False, 32, "G1 duty 0..500000"),
    (0x412E0008, "REG_CAM1_LIGHT2",             RW, False, 32, "C1 duty 0..500000"),
    (0x412F0000, "REG_CAM2_LIGHT",              RW, False, 32, "G2 duty 0..500000"),
    (0x412F0008, "REG_CAM3_LIGHT",              RW, False, 32, "C2 duty 0..500000"),
    (0x41300000, "REG_SWRSTN_PWM",              RW, True,  1,  "1 = light PWMs run, 0 = all lights off"),
    (0x41310000, "REG_HYBRID_MODE_EN",          RW, False, 1,  ""),
    (0x41310008, "REG_TRIG_GATE_BYPASS",        RW, False, 1,  "0 = gated (default), 1 = continuous"),
    (0x41320000, "REG_PROG_MAX_DEVIATION",      RW, False, 32, ""),
    (0x41330000, "REG_PROG_TOO_CLOSE",          RW, False, 32, ""),
    (0x41360000, "REG_SILENCE_TIMEOUT_THRESHOLD", RW, False, 32, "seconds"),
    (0x413A0000, "REG_SEQ_CFG1",                RW, False, 32, "leadOn / leadOff / lateSlack"),
    (0x413A0008, "REG_SEQ_CFG2",                RW, False, 32, "epdReject / goodOffset / firstDef / mode"),
    (0x413C0000, "REG_FEATURE_DIS",             RW, False, 32, "bit 0 = 1: B3 off (old camera start)"),
]
BY_ADDR = {r[0]: r for r in REGISTERS}
BY_NAME = {}
for r in REGISTERS:
    BY_NAME[r[1].upper()] = r
    BY_NAME[r[1].upper().replace("REG_", "", 1)] = r

# Input pins shown as name(gnd) / name(vcc) on a read: address -> (bit, signal, bit value at VCC).
# From the TriggerBoard Field Debug Guide, section 1 (Input Validation).
INPUT_SIGNALS = {
    0x43C00100: [
        (10, "e2e_proxy",        0),
        (11, "Flap_detect",      0),
    ],
    0x41270008: [
        (3,  "Bad_conveyor",     0),
        (5,  "Double_carton",    1),
        (6,  "Feeder_Status",    1),
        (7,  "Transport_Status", 1),
        (8,  "Machine_Status",   1),
        (10, "encA",             0),
        (11, "Proxy",            0),
    ],
}

YV_IN_FIRST, YV_IN_LAST = 0x43C00100, 0x43C001F8


def crc16_ccitt(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def recv_exact(sock, n):
    data = b""
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise IOError("socket closed -- is triggerboard_broker still running?")
        data += chunk
    return data


def send_request(sock, opcode, payload=b""):
    header = bytes([APP_FRAME_START, opcode]) + len(payload).to_bytes(2, "little")
    crc = crc16_ccitt(header[1:] + payload)  # OPCODE + LEN + payload, excludes START
    sock.sendall(header + payload + crc.to_bytes(2, "little"))


def recv_reply(sock):
    header = recv_exact(sock, 4)
    if header[0] != APP_FRAME_START:
        raise IOError(f"bad frame START: 0x{header[0]:02X}")
    opcode = header[1]
    length = int.from_bytes(header[2:4], "little")
    payload = recv_exact(sock, length) if length else b""
    got_crc = int.from_bytes(recv_exact(sock, 2), "little")
    if crc16_ccitt(header[1:] + payload) != got_crc:
        raise IOError("CRC mismatch on reply")
    return opcode, payload


def raw_write(sock, addr, data):
    send_request(sock, APP_OP_RAW_WRITE, addr.to_bytes(4, "little") + data.to_bytes(4, "little"))
    opcode, payload = recv_reply(sock)
    if opcode == APP_OP_ERROR:
        code = payload[0] if payload else 0
        raise IOError(f"write 0x{addr:08X} rejected: {APP_ERR_NAMES.get(code, code)}")
    if opcode != APP_OP_WRITE_ACK:
        raise IOError(f"write 0x{addr:08X}: unexpected reply opcode 0x{opcode:02X}")


def raw_read(sock, addr):
    send_request(sock, APP_OP_RAW_READ, addr.to_bytes(4, "little"))
    opcode, payload = recv_reply(sock)
    if opcode == APP_OP_ERROR:
        code = payload[0] if payload else 0
        raise IOError(f"read 0x{addr:08X} rejected: {APP_ERR_NAMES.get(code, code)}")
    if opcode != APP_OP_RAW_READ_REPLY or len(payload) != 4:
        raise IOError(f"read 0x{addr:08X}: unexpected reply opcode 0x{opcode:02X} len {len(payload)}")
    return int.from_bytes(payload, "little")


def signed(v, bits):
    return v - (1 << bits) if v >> (bits - 1) & 1 else v


def decode(addr, v):
    """Field decode for a few registers; '' if none."""
    if addr == 0x43C001E0:
        return (f"flapLate {v & 0xFFFF}, lateStart {v >> 16 & 0xFFF}, "
                f"sticky CAM3..1 {v >> 28 & 7:03b}, mode {v >> 31}")
    if addr == 0x413B0000:
        p8 = v & 0xFFFFFF
        mpm = (8 * 0.1413 / (p8 * 20e-9)) * 60 / 1000 if 0 < p8 < 0xFFFFFF else 0.0
        return f"period8 {p8} ({mpm:.1f} m/min), decidedAhead {signed(v >> 24, 8)}"
    if addr == 0x413B0008:
        gm = signed(v >> 16, 16)
        return f"flapHitCnt {v & 0xFFFF}, goodMargin {gm} counts ({gm * 0.1413:.1f} mm)"
    if addr == 0x413A0000:
        return (f"leadOn {v & 0xFFF} ({(v & 0xFFF) * 1024 / 50e3:.2f} ms), "
                f"leadOff {v >> 12 & 0xFFF} ({(v >> 12 & 0xFFF) * 1024 / 50e3:.2f} ms), lateSlack {v >> 24}")
    if addr == 0x413A0008:
        return (f"epdReject {v & 0xFFFF}, goodOffset {v >> 16 & 0xFFF}, "
                f"firstCartonDefault {v >> 29 & 1}, mode {v >> 31}")
    if addr == 0x413C0000:
        return "B3 OFF (old camera start)" if v & 1 else "B3 on"
    if addr == 0x43C00090:
        names = ["encoder", "prox", "e2e prox", "e2e fault", "eject out", "flap sensor"]
        inv = [n for b, n in enumerate(names) if v >> b & 1]
        return "inverted: " + (", ".join(inv) if inv else "none")
    if addr in (0x41280000, 0x41280008):
        return f"{v / 50e3:.2f} ms"
    return ""


def resolve(token):
    """Address or name -> (address, entry or None)."""
    entry = BY_NAME.get(token.upper())
    if entry:
        return entry[0], entry
    try:
        addr = int(token, 0)
    except ValueError:
        sys.exit(f"unknown register name or address: {token}  (see: reg_socket.py list)")
    if addr % 4:
        sys.exit(f"0x{addr:08X} is not 4-byte aligned")
    return addr, BY_ADDR.get(addr)


def describe(addr, entry):
    return f"0x{addr:08X} {entry[1]}" if entry else f"0x{addr:08X} (not in the table)"


def print_value(addr, entry, v):
    d = decode(addr, v)
    print(f"{describe(addr, entry)} = 0x{v:08X} ({v})" + (f"  [{d}]" if d else ""))
    for bit, name, at_vcc in INPUT_SIGNALS.get(addr, []):
        print(f"    {name}({'vcc' if (v >> bit & 1) == at_vcc else 'gnd'})")


def check_access(addr, entry, force):
    """Refuse addresses that are not safe to touch; returns nothing or exits."""
    if entry:
        return
    if YV_IN_FIRST + 4 <= addr <= YV_IN_LAST + 4 and addr % 8 == 4:
        if not force:
            sys.exit(f"REFUSED: 0x{addr:08X} is a YV_GPIO input CTRL word: reading it CLEARS its valid flag.\n"
                     f"Read the data word 0x{addr - 4:08X} instead, or add --force.")
        return
    if not force:
        sys.exit(f"REFUSED: 0x{addr:08X} is not in the register table (an unmapped address gives an AXI\n"
                 f"fault). Check the address (reg_socket.py list), or add --force if you are sure.")


def cmd_read(sock, tokens, force):
    for t in tokens:
        addr, entry = resolve(t)
        check_access(addr, entry, force)
        print_value(addr, entry, raw_read(sock, addr))


def cmd_write(sock, token, value_s, force, yes):
    addr, entry = resolve(token)
    try:
        value = int(value_s, 0)
    except ValueError:
        sys.exit(f"bad value: {value_s}  (decimal, or 0x... hex)")
    if not 0 <= value <= 0xFFFFFFFF:
        sys.exit(f"value out of 32-bit range: {value_s}")
    check_access(addr, entry, force)
    if entry and entry[2] == RO:
        sys.exit(f"REFUSED: {describe(addr, entry)} is READ-ONLY (status / counter from the FPGA).\n"
                 f"Nothing was written. To read it:  python3 reg_socket.py r {entry[1]}")
    if entry and entry[3] and not yes:
        print(f"WARNING: {describe(addr, entry)} has a real effect on the machine: {entry[5]}")
        try:
            answer = input(f"Write 0x{value:08X}? [y/N] ").strip().lower()
        except EOFError:
            answer = ""
        if answer not in ("y", "yes"):
            sys.exit("not written")
    bits = entry[4] if entry else 32
    if value >> bits:
        print(f"note: {describe(addr, entry)} stores only {bits} bit(s); upper bits are dropped")
    before = raw_read(sock, addr)
    raw_write(sock, addr, value)
    after = raw_read(sock, addr)
    print(f"before: 0x{before:08X}   wrote: 0x{value:08X}   readback: 0x{after:08X}")
    mask = (1 << bits) - 1
    if after == value & mask:
        print_value(addr, entry, after)
        print("OK")
    else:
        print(f"MISMATCH: wrote 0x{value & mask:08X}, reads 0x{after:08X}"
              + (" -> address not writable (value unchanged)" if after == before else ""))
        sys.exit(1)


def cmd_list(text):
    t = (text or "").upper()
    for addr, name, acc, risky, bits, note in REGISTERS:
        line = f"0x{addr:08X}  {acc}{'!' if risky else ' '}  {name:36} {note}"
        if not t or t in line.upper():
            print(line)
    print("RO = read only, RW = read / write, ! = real effect on the machine (write asks first)")


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("cmd", choices=["r", "w", "list"])
    parser.add_argument("args", nargs="*", help="r: address(es) / name(s); w: address|name value; list: filter text")
    parser.add_argument("--yes", action="store_true", help="don't ask before writing a risky register")
    parser.add_argument("--force", action="store_true", help="allow addresses that are not in the table")
    parser.add_argument("--socket-path", default=DEFAULT_SOCKET_PATH)
    args = parser.parse_args()

    if args.cmd == "list":
        cmd_list(args.args[0] if args.args else "")
        return
    if args.cmd == "r" and not args.args:
        sys.exit("usage: reg_socket.py r <address|name> [...]")
    if args.cmd == "w" and len(args.args) != 2:
        sys.exit("usage: reg_socket.py w <address|name> <value>")

    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        sock.connect(args.socket_path)
    except OSError as e:
        sys.exit(f"Couldn't connect to {args.socket_path}: {e}\n"
                 f"Is triggerboard_broker running? (host/: make run)")
    try:
        if args.cmd == "r":
            cmd_read(sock, args.args, args.force)
        else:
            cmd_write(sock, args.args[0], args.args[1], args.force, args.yes)
    except IOError as e:
        sys.exit(f"ERROR: {e}")
    finally:
        sock.close()


if __name__ == "__main__":
    main()
