#!/usr/bin/env python3
"""wifi_set.py: store WiFi credentials on the 天気時計 Cardputer over USB.

Asks for the SSID and the password at the terminal (the password is not
echoed), finds the board by its USB serial number, waits for the Forth
console and sends  s" <ssid>" s" <pass>" wifi!  . The credentials go to the
app's own NVS namespace ("tenki"); nothing is written anywhere else.

    ~/.platformio/penv/bin/python tools/wifi_set.py
    CARDPUTER_SERIAL=xx:xx:.. ~/.platformio/penv/bin/python tools/wifi_set.py

Opening the port restarts the board; that is expected.
"""
import getpass
import json
import os
import shutil
import subprocess
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial is missing: run this with PlatformIO's Python, ~/.platformio/penv/bin/python")

SERIAL_NO = os.environ.get("CARDPUTER_SERIAL", "9C:CC:01:E0:AB:0C").upper()


def find_port():
    pio = shutil.which("pio")
    if not pio:
        sys.exit("pio is not on PATH (PlatformIO Core is needed to find the board)")
    out = subprocess.run([pio, "device", "list", "--json-output"], capture_output=True, text=True, check=True).stdout
    for d in json.loads(out):
        if SERIAL_NO in d.get("hwid", "").upper():
            return d["port"]
    sys.exit(f"no device with USB serial {SERIAL_NO}")


def main():
    ssid = input("WiFi SSID: ").strip()
    pw = getpass.getpass("WiFi password (empty for an open network): ")
    for name, v, cap in (("SSID", ssid, 32), ("password", pw, 64)):
        if '"' in v:
            sys.exit(f'the {name} contains a double quote, which the Forth console cannot take; use the keyboard setup instead')
        if len(v.encode()) > cap:
            sys.exit(f"the {name} is longer than {cap} bytes")
    if not ssid:
        sys.exit("empty SSID")

    port = find_port()
    p = serial.Serial()
    p.port, p.baudrate, p.timeout = port, 115200, 0.2
    p.dtr = p.rts = False
    p.open()
    buf, t0 = b"", time.time()
    while time.time() - t0 < 20 and b"to exit" not in buf:
        buf += p.read(4096)
    if b"to exit" not in buf:
        sys.exit("the Forth console did not come up")
    time.sleep(0.5)
    p.read(8192)
    p.write(f's" {ssid}" s" {pw}" wifi!\r'.encode())
    p.read(4096)                      # the echo carries the password: never print it
    print(f"stored for {ssid}; waiting for the board to join...")
    for _ in range(30):
        time.sleep(1)
        p.read(8192)
        p.write(b"net-ok? .\r")
        time.sleep(0.3)
        if b"-1" in p.read(512):
            print("joined.")
            return
    print("not joined after 30 s: check the SSID and password (2.4 GHz only), then run this again.")


if __name__ == "__main__":
    main()
