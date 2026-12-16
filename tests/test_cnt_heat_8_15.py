"""Tests heat_8_15_switch against the fake AC from test_cnt_retry.py (same requirements):

    python tests/test_cnt_heat_8_15.py
"""

import asyncio
import logging
from pathlib import Path
import subprocess
import sys

from aioesphomeapi import ClimateMode
import test_cnt_retry as base

CONFIG = Path(__file__).parent / "cnt_heat_8_15.yaml"
base.BINARY = Path(__file__).parent / ".esphome/build/cnt-heat-8-15-test/.pioenvs/cnt-heat-8-15-test/program"

HEAT, HEAT_OFF, COOL, FAN_ONLY = 0x44, 0x40, 0x34, 0x64
FAN_5, FAN_AUTO = 0x70, 0xA0


async def climate(d, **kwargs):
    d.client.climate_command(d.keys["AC"], **kwargs)
    await asyncio.sleep(1.8)


async def switch(d, state):
    d.switch("Heat 8-15", state)
    await asyncio.sleep(1.8)


async def offset(d, value):
    d.client.number_command(d.keys["Offset"], value)
    await asyncio.sleep(0.2)


def check(d, mode, raw, fan, on):
    assert (d.ac.state[0], d.ac.state[1], d.ac.state[3]) == (mode, raw, fan), bytes(d.ac.state).hex(" ")
    assert d.states[d.keys["Heat 8-15"]].state is on
    assert d.count("resending") == 0


async def switch_on_off(d):
    await switch(d, True)
    check(d, HEAT, 30, FAN_5, True)
    await switch(d, False)
    check(d, HEAT, 32, FAN_AUTO, False)


async def setpoints(d):
    for target, raw in ((15.5, 30), (12.5, 25), (7, 16)):
        await climate(d, target_temperature=target)
        check(d, HEAT, raw, FAN_5, True)
    await climate(d, target_temperature=16)
    check(d, HEAT, 32, FAN_AUTO, False)


async def other_modes(d):
    for mode, raw_mode in ((ClimateMode.COOL, COOL), (ClimateMode.FAN_ONLY, FAN_ONLY)):
        await climate(d, mode=mode)
        await climate(d, target_temperature=14)
        check(d, raw_mode, 32, 0x50, False)
    assert d.count("only supported in Heat") == 2


async def overrides_are_logged(d):
    await switch(d, True)
    d.logs.clear()
    await climate(d, custom_fan_mode="Automatic")
    check(d, HEAT, 30, FAN_5, True)
    assert d.count("overriding the fan speed") == 1
    await climate(d, custom_preset="Powerful")
    check(d, HEAT, 30, FAN_5, True)
    assert d.ac.state[5] & 0x2F == 0
    assert d.count("clearing the preset") == 1


async def leave_while_off(d):
    await switch(d, True)
    await climate(d, mode=ClimateMode.OFF)
    check(d, HEAT_OFF, 30, FAN_5, False)
    await climate(d, target_temperature=20)
    check(d, HEAT_OFF, 40, FAN_AUTO, False)
    await climate(d, mode=ClimateMode.HEAT)
    check(d, HEAT, 40, FAN_AUTO, False)


async def switch_on_while_off(d):
    await switch(d, True)
    await climate(d, mode=ClimateMode.OFF)
    await switch(d, True)
    check(d, HEAT, 30, FAN_5, True)


async def leave_to_cool(d):
    await switch(d, True)
    await climate(d, mode=ClimateMode.COOL)
    check(d, COOL, 32, FAN_AUTO, False)


async def positive_offset(d):
    await offset(d, 1)
    await climate(d, target_temperature=16)
    check(d, HEAT, 32, 0x50, False)
    await climate(d, custom_fan_mode="5")  # A raw setpoint below 16 °C would enter 8/15 here
    check(d, HEAT, 32, FAN_5, False)
    await climate(d, target_temperature=15)
    check(d, HEAT, 28, FAN_5, True)


async def negative_offset(d):
    await offset(d, -1)
    await switch(d, True)
    await switch(d, False)
    # HA shows 15 °C now, but nobody asked for 8/15
    await climate(d, custom_fan_mode="4")
    check(d, HEAT, 32, 0x60, False)
    await climate(d, target_temperature=15.5)
    check(d, HEAT, 30, FAN_5, True)


async def large_offset(d):
    await offset(d, 10)
    await climate(d, target_temperature=8)
    check(d, HEAT, 16, FAN_5, True)
    await climate(d, swing_mode=0)  # HA shows 18 °C now, 8/15 stays on
    check(d, HEAT, 16, FAN_5, True)


TESTS = [
    switch_on_off,
    setpoints,
    other_modes,
    overrides_are_logged,
    leave_while_off,
    switch_on_while_off,
    leave_to_cool,
    positive_offset,
    negative_offset,
    large_offset,
]

if __name__ == "__main__":
    logging.getLogger("aioesphomeapi").setLevel(logging.CRITICAL)
    subprocess.run([sys.executable, "-m", "esphome", "-q", "compile", CONFIG], check=True, stdout=subprocess.DEVNULL)
    for test in TESTS:
        asyncio.run(base.run(test))
        print(f"PASS {test.__name__}", flush=True)
