#!/usr/bin/env python3
"""Set the AMOLED clock's RTC from this computer's clock over USB serial."""
import sys
import time

import serial  # pyserial (comes with esptool)

port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.2
s.dtr = s.rts = False  # don't reset the ESP32-S3 when opening the port
s.open()
time.sleep(1.5)  # let it finish booting if it did restart
for attempt in range(5):
    s.reset_input_buffer()
    s.write(f"T{int(time.time())}\n".encode())
    end = time.time() + 2
    while time.time() < end:
        line = s.readline().decode(errors="replace").strip()
        if line.startswith("OK"):
            print(f"Clock set: board reports {line[3:]}, computer {int(time.time())}")
            sys.exit(0)
    time.sleep(1)
print("No reply from the clock. Is it running the clock firmware?")
sys.exit(1)
