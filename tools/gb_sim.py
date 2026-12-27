#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Rey Osman
# SPDX-License-Identifier: Apache-2.0
"""Pretend to be Gadgetbridge over BLE (PC Bluetooth) to test the watch.
Usage: gb_sim.py [demo|time|notify|call|endcall|music|alarm|weather]   (needs bleak)"""
import asyncio, sys, time, json
from bleak import BleakScanner, BleakClient

NAME = "Bangle.js DAMN"
RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   # phone writes
TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   # watch notifies

def gb(obj): return "\x10GB(" + json.dumps(obj, separators=(",", ":")).replace("\\\\x", "\\x") + ")\n"

def set_time():
    ts = int(time.time()); tz = -time.timezone / 3600 if not time.localtime().tm_isdst else -time.altzone / 3600
    return f"\x10setTime({ts});E.setTimeZone({tz});(s=>s&&(s.timezone={tz},require('Storage').write('setting.json',s)))(require('Storage').readJSON('setting.json',1))\n"

MSGS = {
    "time":    [set_time()],
    "notify":  [gb({"t": "notify", "id": 1001, "src": "WhatsApp", "title": "Mum", "body": "Dinner at 7? Bring the caf\\xe9 cake please"})],
    "call":    [gb({"t": "call", "cmd": "incoming", "name": "Mum", "number": "+44 7700 900123"})],
    "endcall": [gb({"t": "call", "cmd": "end", "name": "", "number": ""})],
    "music":   [gb({"t": "musicinfo", "artist": "Daft Punk", "track": "Contact", "album": "RAM", "dur": 381}),
                gb({"t": "musicstate", "state": "play", "position": 12, "shuffle": 0, "repeat": 0})],
    "alarm":   [gb({"t": "alarm", "d": [{"h": 7, "m": 0, "rep": 31, "on": True}, {"h": 9, "m": 30, "rep": 96, "on": True}]})],
    "weather": [gb({"t": "weather", "temp": 285.15, "hum": 70, "txt": "Light rain", "wind": 12, "loc": "London"})],
}
MSGS["demo"] = MSGS["time"] + MSGS["music"] + MSGS["alarm"] + MSGS["weather"] + MSGS["notify"]

async def main(which):
    dev = await BleakScanner.find_device_by_name(NAME, timeout=15)
    if not dev: print("watch not found"); return
    async with BleakClient(dev) as c:
        got = []
        await c.start_notify(TX, lambda _, d: got.append(d))
        await asyncio.sleep(1.0)
        for m in MSGS[which]:
            data = m.encode("latin-1")
            for i in range(0, len(data), 20):
                await c.write_gatt_char(RX, data[i:i+20], response=False)
                await asyncio.sleep(0.02)
            await asyncio.sleep(0.3)
        await asyncio.sleep(1.5)
        print("watch said:", b"".join(got).decode("latin-1").replace("\r\n", " | "))

asyncio.run(main(sys.argv[1] if len(sys.argv) > 1 else "demo"))
