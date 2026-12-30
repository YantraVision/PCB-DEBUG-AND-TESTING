# Trigger board I/O test bench

Flip a switch to send 24 V in. Click an output bit to light an LED. This is a simulation and is not connected to the real board.

## I/O board

10 switches in, 10 LEDs with load resistors out

### Input switches, 24 V

### Output LEDs, 12 V

WatchDog LED off

Do stop on error LED off

Feeder on/off LED off

Slow speed LED off

Sync error LED off

Golden on/off LED off

Inspection on/off LED off

Output 8 not in guide

Output 9 not in guide

Output 10 not in guide

Tagged wires\
24 V in, 12 V out

## DB37 distribution board

Connects each DB37 pin to its own screw terminal

DB37 cable\
24 V in, 12 V out

## Optocoupler V3 board

Light carries the signal, so 24 V and 12 V never touch the FPGA

### Optocoupler (input)

e2e_proxy: 0 V, internal LED dark, transistor off. Bit 10 reads 1.

### Optorelay (output)

WatchDog: bit 0 is 0, internal LED dark, contact open.

Ribbon cable, J7\
logic side

## Trigger board

The FPGA holds each signal as one register bit

### Input registers (read)

0x41270008 = 0xC08

1  
11

1  
10

0  
9

0  
8

0  
7

0  
6

0  
5

0  
4

1  
3

0  
2

0  
1

0  
0

0x43C00100 = 0xC00

1  
11

1  
10

0  
9

0  
8

0  
7

0  
6

0  
5

0  
4

0  
3

0  
2

0  
1

0  
0

### Output register (click a bit)

0x41270000 = 0x00

On now: none

USB / UART\
to the PC

## PC running reg_socket.py

### Read inputs

### Write outputs

Each write turns on that output and turns the others off, as on the real board.

```
$ python3 reg_socket.py r 0x41270008
0x41270008 REG_SYSTEM_STATUS_AGGREGATE = 0x00000C28 (3112)
    Bad_conveyor(gnd)
    Double_carton(vcc)
    Feeder_Status(gnd)
    Transport_Status(gnd)
    Machine_Status(gnd)
    Proxy(gnd)
    encA(gnd)
$ python3 reg_socket.py w 0x41270000 0x41
before: 0x00000001   wrote: 0x00000041   readback: 0x00000041
OK
$ python3 reg_socket.py w 0x41270000 0x1
before: 0x00000041   wrote: 0x00000001   readback: 0x00000001
OK
$ python3 reg_socket.py w 0x41270000 0x0
before: 0x00000001   wrote: 0x00000000   readback: 0x00000000
OK
$ python3 reg_socket.py w 0x41270000 0x2
before: 0x00000000   wrote: 0x00000002   readback: 0x00000002
OK
$ python3 reg_socket.py w 0x41270000 0x0
before: 0x00000002   wrote: 0x00000000   readback: 0x00000000
OK
$ python3 reg_socket.py w 0x41270000 0x4
before: 0x00000000   wrote: 0x00000004   readback: 0x00000004
OK
$ python3 reg_socket.py w 0x41270000 0x0
before: 0x00000004   wrote: 0x00000000   readback: 0x00000000
OK
$ python3 reg_socket.py w 0x41270000 0x1
before: 0x00000000   wrote: 0x00000001   readback: 0x00000001
OK
$ python3 reg_socket.py w 0x41270000 0x0
before: 0x00000001   wrote: 0x00000000   readback: 0x00000000
OK

```

### Or type a command

r 0x41270008

## Input path

1. Switch on puts 24 V on the line.
2. The optocoupler passes it to the FPGA as a logic signal.
3. One register bit changes.
4. The PC reads it as gnd or vcc.

## Output path

1. The PC writes a value to 0x41270000.
2. Each bit at 1 drives one optorelay.
3. The optorelay switches 12 V to the load.
4. The LED lights through its resistor.

## Still to confirm

- Switch and LED order here follows the bit table. Match it to your wire tags.
- encB has no known bit yet, so its switch changes no register.
- Outputs 8 to 10 are not named in the debug guide.
- The photo's colour bands look like 1 kΩ on seven LEDs and 560 Ω on three.