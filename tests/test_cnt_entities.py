"""Tests the CNT sensors, setpoint limits and the connection state against the fake AC from test_cnt_retry.py (same
requirements):

    python tests/test_cnt_entities.py
"""

import asyncio
import logging
import os
from pathlib import Path
import subprocess
import sys
import time

import test_cnt_retry as base

CONFIG = Path(__file__).parent / "cnt_entities.yaml"
base.BINARY = Path(__file__).parent / ".esphome/build/cnt-entities-test/.pioenvs/cnt-entities-test/program"


class FakeAC(base.FakeAC):
    inside = 22
    outside = 5
    power = 20
    silent = False

    def __init__(self):
        super().__init__()
        self.created = time.monotonic()  # The program is started right after this

    def respond(self):
        if self.silent:
            return
        payload = self.state + [0x00] * 6 + [self.inside, self.outside, 0xFF] + [0x80] * 13
        payload[26:29] = [self.power & 0xFF, self.power >> 8, 0]
        asyncio.get_running_loop().call_later(self.poll_delay, os.write, self.fd, base.frame(0x70, payload))


base.FakeAC = FakeAC


def state(d, name):
    return d.states[d.keys[name]].state


async def offset(d, value):
    d.client.number_command(d.keys["Offset"], value)
    await asyncio.sleep(0.2)


async def first_poll_right_away(d):
    assert d.ac.polls[0] - d.ac.created < 3  # Not only after the poll interval of 5 s
    assert d.states[d.keys["AC"]].target_temperature == 22


async def inside_with_external_sensor(d):
    assert state(d, "Inside") == 22
    d.ac.inside = 27
    await asyncio.sleep(10.5)  # The throttle filter drops the first poll with the new value
    assert state(d, "Inside") == 27
    assert d.states[d.keys["AC"]].current_temperature == 19.5


async def filtered_sensor(d):
    assert state(d, "Outside") == 7
    d.ac.outside = 7  # The filtered value before is 7 as well
    await asyncio.sleep(5.5)
    assert state(d, "Outside") == 9


async def energy(d):
    # 20 W for about 30 s, then 700 W for at most one poll interval (counted with the new value) plus 5 s
    await asyncio.sleep(30)
    d.ac.power = 700
    await asyncio.sleep(6)
    assert 700 * 5 / 3600 * 0.9 < state(d, "Energy") < 20 * 35 / 3600 + 700 * 10.5 / 3600


async def setpoint_limits(d):
    d.ac.state[3] = 0x70  # Fan 5: a raw setpoint below 16 °C would enter 8/15
    await asyncio.sleep(5.5)
    for value, target, raw in ((3, 16, 32), (-5, 30, 60), (3, 24, 42), (0, 24, 48)):
        await offset(d, value)
        d.temperature(target)
        await asyncio.sleep(1.5)
        assert d.ac.commands[-1][1][1] == raw, (value, target, d.ac.commands[-1][1])


async def setpoint_rounding(d):
    for fahrenheit, raw in ((73, 46), (72, 44), (61, 32), (86, 60)):
        d.temperature((fahrenheit - 32) / 1.8)
        await asyncio.sleep(1.5)
        assert d.ac.commands[-1][1][1] == raw, fahrenheit


async def temperature_overflow(d):
    await offset(d, 5)
    d.ac.inside = 126  # 131 does not fit into an int8_t
    await asyncio.sleep(5.5)
    assert state(d, "Inside") == 22
    assert d.count("out of range inside temperature: 131") == 1


async def unsupported_position(d):
    d.client.select_command(d.keys["Horizontal"], "left")
    await asyncio.sleep(1.5)
    d.ac.state[4] = 0x30  # No horizontal position reported
    await asyncio.sleep(6)
    assert d.count("Invalid index") == 0


async def silent_ac(d):
    assert state(d, "Connection") is True
    d.ac.silent = True
    await asyncio.sleep(33)
    assert d.count("No answer from the AC for 30 s") == 1
    assert state(d, "Connection") is False
    d.ac.silent = False
    await asyncio.sleep(5.5)
    assert d.count("AC answers again") == 1
    assert state(d, "Connection") is True


async def offset_survives_reboot(d):
    assert state(d, "Offset") == 0
    await offset(d, 3)
    await asyncio.sleep(2.5)
    d.process.kill()
    d.process.wait()
    again = await base.Device(d.home).start()
    try:
        assert state(again, "Offset") == 3
        assert again.states[again.keys["AC"]].target_temperature == 25  # 22 °C from the AC
    finally:
        again.process.kill()


TESTS = [
    first_poll_right_away,
    inside_with_external_sensor,
    filtered_sensor,
    energy,
    setpoint_limits,
    setpoint_rounding,
    temperature_overflow,
    unsupported_position,
    silent_ac,
    offset_survives_reboot,
]

if __name__ == "__main__":
    logging.getLogger("aioesphomeapi").setLevel(logging.CRITICAL)
    subprocess.run([sys.executable, "-m", "esphome", "-q", "compile", CONFIG], check=True, stdout=subprocess.DEVNULL)
    for test in TESTS:
        asyncio.run(base.run(test))
        print(f"PASS {test.__name__}", flush=True)
