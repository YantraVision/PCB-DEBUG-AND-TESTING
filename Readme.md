# OPTO_INPUT COMMAND

## Flap Detect and 2nd Proxy (E2E)

```
python3 reg_socket.py r 0x43C00100
```

**Notes:** Run the command for Flap Detect and 2nd Proxy (E2E).

## Rest of the signals

```
python3 reg_socket.py r 0x41270008
```

**Notes:** Run the command for the signals listed below:

- Bad_conveyor
- Double_carton
- Feeder_Status
- Transport_Status
- Machine_Status
- encA
- Proxy

# OPTO_OUTPUT COMMAND

| Bit | Signal | Command |
|---|---|---|
| 0 | WatchDog | `python3 reg_socket.py w 0x41270000 0x1` |
| 1 | Do stop on error | `python3 reg_socket.py w 0x41270000 0x2` |
| 2 | Feeder on/off | `python3 reg_socket.py w 0x41270000 0x4` |
| 3 | Slow speed | `python3 reg_socket.py w 0x41270000 0x8` |
| 4 | Sync error | `python3 reg_socket.py w 0x41270000 0x10` |
| 5 | Golden on/off | `python3 reg_socket.py w 0x41270000 0x20` |
| 6 | Inspection on/off | `python3 reg_socket.py w 0x41270000 0x40` |
