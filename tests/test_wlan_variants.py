"""Tests the WLAN (DNSK-P11) protocol against a fake AC on a pseudo terminal.

Covers the answers some units send instead of the ones the component was written against (0x3A header,
0x90 packet types, query responses that are not 125 bytes long, 0x11 pings and telemetry), packets that are
longer than 256 bytes or arrive back to back, report fields with long values, answers to packets after one
that was not answered, sync packets during the handshake, the retry of a handshake that did not finish, and the
layout of the set command, commands the AC misses, rejects or answers late, an AC that restarts, a switch or
select reverted before the late report of a command, and the presets CN-WLAN offers.

Needs a venv with ESPHome (aioesphomeapi comes with it) on Linux or macOS:

    python tests/test_wlan_variants.py
"""

import asyncio
import contextlib
import logging
import math
import os
from pathlib import Path
import pty
import re
import subprocess
import sys
import tempfile
import tty

from aioesphomeapi import APIClient, ClimateAction, ClimateMode, LogLevel

CONFIG = Path(__file__).parent / "wlan_variants.yaml"
BINARY = Path(__file__).parent / ".esphome/build/wlan-variants-test/.pioenvs/wlan-variants-test/program"

# Handshake request type -> answer type, the AC does not answer 00 06
HANDSHAKE = {
    (0x00, 0x09): (0x00, 0x89),
    (0x00, 0x0C): (0x00, 0x8C),
    (0x00, 0x10): (0x00, 0x90),
    (0x00, 0x11): (0x00, 0x91),
    (0x00, 0x12): (0x00, 0x92),
    (0x00, 0x41): (0x00, 0xC1),
    (0x01, 0x4C): (0x01, 0xCC),
    (0x10, 0x00): (0x10, 0x80),
    (0x10, 0x01): (0x10, 0x81),
    (0x00, 0x18): (0x00, 0x98),
    (0x01, 0x00): (0x01, 0x80),  # Handshake 12 and 16
}

# The keys CMD_POLL asks for, in its order. The query response answers in the same order, the component reads
# the values at fixed offsets.
QUERY_KEYS = [0x80, 0xB0, 0x31, 0xA0, 0xA1, 0xA5, 0xA4, 0xB2, 0x35, 0x33, 0x34, 0x32, 0xBB, 0xBE, 0x20, 0x21]

START = {
    0x80: 0x30,  # Power on
    0xB0: 0x43,  # Heat
    0x31: 44,  # Target 22 °C
    0xA0: 0x34,  # Fan 3
    0xA1: 0x42,  # Swing off
    0xA5: 0x43,  # Horizontal center
    0xA4: 0x43,  # Vertical center
    0xB2: 0x41,  # Preset normal
    0x35: 0x42,
    0x33: 0x42,  # nanoeX off
    0x34: 0x42,
    0x32: 0x42,
    0xBB: 21,  # Inside 21 °C
    0xBE: 7,  # Outside 7 °C
    0x20: 0x42,
    0x21: 0x42,
}

# The answers the component was written against
STANDARD = {"header": 0x5A, "type": 0x10, "query_type": 0x89, "query_length": 125}
# The answers bl0ckstat/esphome-panasonic-ac handles for CS-RU*YKA units
VARIANT = {"header": 0x3A, "type": 0x90, "query_type": 0xC9, "query_length": 140}


def frame(header, counter, t1, t2, payload):
    data = bytes([header, counter, t1, t2, len(payload) >> 8, len(payload) & 0xFF, *payload])
    return data + bytes([-sum(data) & 0xFF])


def data_payload(pairs, extra=0):
    """Pair count, then each pair as [0x00 or 0x02] [key] [length] [value], as in CMD_POLL. A value is a byte or a
    list of bytes."""
    payload = [0x01, 0x01, 0x30, 0x01, len(pairs) + extra]
    for key, value in pairs:
        value = value if isinstance(value, list) else [value]
        payload += [0x02 if 0x20 <= key < 0x40 else 0x00, key, len(value), *value]
    return payload


def query_payload(state, length, keys):
    payload = data_payload([(key, state.get(key, 0)) for key in keys], extra=1)
    # The last key, 0x86, carries a long value. Its length is what differs between the models.
    blob = length - 7 - len(payload) - 3
    return payload + [0x00, 0x86, blob] + [0x00] * blob


# Answer to handshake 2 of a unit that still holds an older session, seen on a real unit
SYNC_ANSWER = bytes([0x66, 0x08, 0x00, 0x01, 0x81, 0x76])

# Report a CS-Z35ZKEW sends after the handshake: 0x86 has a 46 byte value
LONG_FIELD = (0x86, [0x2A, 0x00, 0x00, 0x0B, 0x01, 0x01, 0x48, 0x30, 0x30, 0x30] + [0x00] * 36)
CS_Z35ZKEW_REPORT = [LONG_FIELD, (0x88, 0x42)]


class FakeAC:
    def __init__(self, variant, query_keys=QUERY_KEYS):
        self.fd, slave = pty.openpty()
        tty.setraw(slave)
        self.port = os.ttyname(slave)
        self.variant = variant
        self.query_keys = query_keys
        self.state = dict(START)
        self.counter = 0x10  # Counter of the packets the AC sends on its own
        self.received = []  # Every packet from the ESP
        self.sets = []  # Every set command after the handshake
        self.handshake_13 = False
        self.ping_in_handshake = False
        self.joined = False  # Answer handshake 13 and send the next packet in one write
        self.handshake_10_length = 0  # Payload length of the answer to handshake 10
        self.sync_answers = 0  # Answer that many handshake 2 packets with SYNC_ANSWER
        self.silent_until = 0  # Ignore the ESP until this time (loop time)
        self.after_handshake_15 = []  # (t1, t2, payload) the AC sends on its own after handshake 15
        self.after_command = []  # (t1, t2, payload) the AC sends on its own after acknowledging a command
        self.answer_delay = 0  # Seconds until a set command is answered
        self.lose = 0  # Ignore that many set commands
        self.reject = False  # Accept no set command
        self.no_session = False  # The AC restarted: ignore everything until a new handshake starts
        self.rejected = []  # Set commands the AC did not accept
        self.report_delay = 0  # Seconds between the ack of a command and its report (about 1.4 s on a CS-Z35ZKEW)
        self.report_counters = []  # Counter of every report we sent
        self.unexpected = []
        self.next_write = 0
        self.buffer = b""
        asyncio.get_running_loop().add_reader(self.fd, self.read)

    def send(self, data):
        # Keep our packets apart: the ESP joins bytes that arrive within 20 ms into one packet
        loop = asyncio.get_running_loop()
        self.next_write = max(loop.time() + 0.05, self.next_write + 0.06)
        loop.call_at(self.next_write, os.write, self.fd, data)

    def answer(self, request, t1, t2, payload=()):
        self.send(frame(self.variant["header"], request[1], t1, t2, list(payload)))

    def unsolicited(self, t1, t2, payload=(), advance=True):
        if t2 == 0x0A:
            self.report_counters.append(self.counter)
        self.send(frame(self.variant["header"], self.counter, t1, t2, list(payload)))
        if advance:  # Whether the next packet we start gets the next counter
            self.counter = 0x01 if self.counter == 0xFE else self.counter + 1

    def count(self, t1, t2):
        return sum(p[2] == t1 and p[3] == t2 for p in self.received)

    def read(self):
        self.buffer += os.read(self.fd, 256)
        while len(self.buffer) >= 6 and len(self.buffer) >= 7 + (self.buffer[4] << 8 | self.buffer[5]):
            length = 7 + (self.buffer[4] << 8 | self.buffer[5])
            packet, self.buffer = self.buffer[:length], self.buffer[length:]
            if packet[0] != 0x5A or sum(packet) & 0xFF != 0:
                self.unexpected.append(packet)
                continue
            self.received.append(packet)
            if asyncio.get_running_loop().time() >= self.silent_until:
                self.handle(packet)

    def handle(self, p):
        kind = (p[2], p[3])
        if self.no_session:
            if kind != (0x00, 0x06):
                return
            self.no_session = False
        if kind == (0x10, 0x08) and self.handshake_13 and self.lose:
            self.lose -= 1
            return
        if kind == (0x10, 0x08) and self.handshake_13 and self.answer_delay:
            asyncio.get_running_loop().call_later(self.answer_delay, self.handle_set, p)
            return
        if kind == (0x00, 0x09) and self.sync_answers > 0:
            self.sync_answers -= 1
            self.send(SYNC_ANSWER)
        elif kind == (0x10, 0x01) and self.handshake_10_length:
            self.answer(p, 0x10, 0x81, [0x01] * self.handshake_10_length)
        elif kind in HANDSHAKE:
            self.answer(p, *HANDSHAKE[kind])
            if kind == (0x00, 0x0C) and self.ping_in_handshake:
                self.unsolicited(0x01, 0x01)
        elif kind == (0x10, 0x08) and not self.handshake_13:
            self.handshake_13 = True
            if self.joined:
                # The answer is 15 bytes and ends in 0x83, the next packet starts with 0x5A
                ack = frame(self.variant["header"], p[1], 0x10, 0x88, [0x00, 0x01, 0x30, 0x01, 0x01, 0x02, 0x42, 0x00])
                assert len(ack) == 15 and ack[14] == 0x83
                self.send(ack + frame(self.variant["header"], self.counter, 0x01, 0x09, []))
                self.counter += 1
                return
            self.answer(p, 0x10, 0x88)
            self.unsolicited(0x01, 0x09)
        elif kind == (0x00, 0x06):
            self.handshake_13 = False  # A new handshake
        elif kind == (0x01, 0x89):  # Handshake 14
            self.unsolicited(0x00, 0x20)
        elif kind == (0x00, 0xA0):  # Handshake 15
            for packet in self.after_handshake_15:
                self.unsolicited(*packet)
        elif kind in ((0x10, 0x8A), (0x01, 0x81)):
            pass  # Report ack and ping answer
        elif kind == (0x10, 0x09):  # Poll
            self.answer(
                p,
                self.variant["type"],
                self.variant["query_type"],
                query_payload(self.state, self.variant["query_length"], self.query_keys),
            )
        elif kind == (0x10, 0x08):  # Set command
            self.handle_set(p)
        else:
            self.unexpected.append(p)

    def handle_set(self, p):
        pairs = [(p[12 + 4 * i], p[14 + 4 * i]) for i in range(p[10])]
        self.sets.append(p)
        # Like a CS-Z35ZKEW: a key with the wrong first byte is not known, the command is answered with status 3
        if self.reject or any(p[11 + 4 * i] != (0x02 if key < 0x80 else 0x00) for i, (key, _) in enumerate(pairs)):
            self.rejected.append(p)
            self.answer(p, self.variant["type"], 0x88, [0x03, *p[7:-1]])
            return
        self.state.update(pairs)
        self.answer(p, self.variant["type"], 0x88)
        for packet in self.after_command:
            self.unsolicited(*packet)
        report = (self.variant["type"], 0x0A, data_payload(pairs))
        if self.report_delay:
            asyncio.get_running_loop().call_later(self.report_delay, self.unsolicited, *report)
        else:
            self.unsolicited(*report)


class Device:
    def __init__(self, home=None):
        self.home = home or tempfile.mkdtemp()  # The host platform stores preferences there

    async def start(self, ac, wait=25):
        self.ac = ac
        self.process = subprocess.Popen(
            [BINARY],
            env={**os.environ, "AC_PORT": self.ac.port, "HOME": self.home},
            stdout=subprocess.DEVNULL,
            stderr=subprocess.STDOUT,
        )
        self.client = APIClient("127.0.0.1", 16054, None)
        for _ in range(50):
            with contextlib.suppress(Exception):
                await self.client.connect()
                break
            await asyncio.sleep(0.1)
        self.logs = []
        self.client.subscribe_logs(
            lambda m: self.logs.append(re.sub(r"\x1b\[[\d;]*m", "", m.message.decode())), LogLevel.LOG_LEVEL_VERBOSE
        )
        entities = (await self.client.list_entities_services())[0]
        self.keys = {e.name: e.key for e in entities}
        self.entities = {e.name: e for e in entities}
        self.states = {}
        self.client.subscribe_states(lambda s: self.states.__setitem__(s.key, s))
        # Sync packet: starts the handshake now instead of 10 s after boot
        os.write(self.ac.fd, bytes([0x66, 0x00, 0x00, 0x00, 0x00, 0x00]))
        for _ in range(wait * 10):
            if self.count("initialized"):
                break
            await asyncio.sleep(0.1)
        await asyncio.sleep(0.3)
        return self

    async def stop(self):
        self.process.kill()
        self.process.wait()
        asyncio.get_running_loop().remove_reader(self.ac.fd)
        os.close(self.ac.fd)

    @property
    def climate(self):
        return self.states[self.keys["AC"]]

    def count(self, text):
        return sum(text in line for line in self.logs)

    def check_clean(self, allowed=()):
        assert not self.ac.unexpected, [p.hex(" ") for p in self.ac.unexpected]
        for text in ("Dropping", "unknown", "Correcting shifted", "Resending", "overflow"):
            if text not in allowed:
                assert self.count(text) == 0, text


def assert_start_state(d):
    assert d.count("initialized") == 1
    assert d.climate.mode == ClimateMode.HEAT
    assert d.climate.action == ClimateAction.HEATING  # 21 °C inside, set by the poll and not only by a report
    assert d.climate.target_temperature == 22
    assert d.climate.current_temperature == 21
    assert d.climate.custom_fan_mode == "3"
    assert d.states[d.keys["Outside"]].state == 7


def pair_prefixes(packet):
    """The byte before each key of a set command."""
    return {packet[12 + 4 * i]: packet[11 + 4 * i] for i in range(packet[10])}


async def set_and_report(d):
    d.client.climate_command(d.keys["AC"], target_temperature=24)
    await asyncio.sleep(0.6)
    assert len(d.ac.sets) == 1
    # The original adapter sends 0x02 before the target temperature key, see CMD_POLL
    assert pair_prefixes(d.ac.sets[0]) == {0x31: 0x02}
    assert d.ac.count(0x10, 0x8A) == 1  # Report acknowledged
    assert d.climate.target_temperature == 24

    d.client.climate_command(d.keys["AC"], mode=ClimateMode.COOL, target_temperature=23)
    await asyncio.sleep(0.6)
    assert len(d.ac.sets) == 2
    assert pair_prefixes(d.ac.sets[1]) == {0xB0: 0x00, 0x80: 0x00, 0x31: 0x02}
    assert d.ac.count(0x10, 0x8A) == 2
    assert d.climate.mode == ClimateMode.COOL
    assert d.climate.target_temperature == 23


async def nanoex_and_preset(d):
    d.client.switch_command(d.keys["NanoeX"], True)
    await asyncio.sleep(0.6)
    assert d.ac.state[0x33] == 0x45
    assert d.states[d.keys["NanoeX"]].state

    d.client.climate_command(d.keys["AC"], custom_preset="Powerful")
    await asyncio.sleep(0.6)
    assert d.ac.state[0xB2] == 0x42
    assert d.climate.custom_preset == "Powerful"
    assert not d.ac.rejected
    # nanoeX and the preset keys are 16 bit keys 02 33, 02 34 and 02 35 as well
    assert pair_prefixes(d.ac.sets[-1]) == {0xB2: 0x00, 0x35: 0x02, 0x34: 0x02}


async def standard_unit(d):
    assert_start_state(d)
    # Auto Comfort is only implemented for CN-CNT
    assert list(d.entities["AC"].supported_custom_presets) == ["Normal", "Powerful", "Quiet"]
    # CN-WLAN has no value for "auto" and "swing"
    assert list(d.entities["Horizontal swing"].options) == ["left", "left_center", "center", "right_center", "right"]
    assert list(d.entities["Vertical swing"].options) == ["up", "up_center", "center", "down_center", "down"]
    d.ac.unsolicited(0x01, 0x01)  # Ping
    await asyncio.sleep(0.3)
    assert d.ac.count(0x01, 0x81) == 1
    await set_and_report(d)
    await nanoex_and_preset(d)


async def variant_unit(d):
    assert d.ac.count(0x01, 0x81) == 1  # Ping during the handshake answered
    assert_start_state(d)
    assert d.count("Received query response (90 C9, 140 bytes)") == 1

    d.ac.unsolicited(0x11, 0x01)  # Second kind of ping
    await asyncio.sleep(0.3)
    assert d.ac.count(0x01, 0x81) == 2

    d.ac.unsolicited(0x11, 0x03, [0x3C, 0x01] + [0x00] * 160, advance=False)  # Telemetry, ignored
    await asyncio.sleep(0.3)
    assert d.count("Ignoring telemetry") == 1

    await set_and_report(d)


async def unexpected_layout(d):
    assert d.count("initialized") == 1
    # The fields are not where they are read from, so the whole response is dropped
    assert d.count("Ignoring query response, field 0xBB is not at offset 60") == 1
    assert math.isnan(d.climate.target_temperature)
    assert math.isnan(d.climate.current_temperature)


async def joined_packets(d):
    assert d.ac.count(0x00, 0x09) == 1  # One handshake, the joined packets are handled one after the other
    assert_start_state(d)


async def long_handshake_answer(d):
    assert d.ac.count(0x10, 0x01) == 1  # The 297 byte answer to handshake 10 is used on the first try
    assert_start_state(d)


async def sync_during_handshake(d):
    # The sync packet that starts the handshake, then 3 answers to handshake 2
    assert d.count("Received sync packet, triggering initialization") == 1
    assert d.count("Received sync packet") == 4
    assert d.count("starting over") == 0
    assert_start_state(d)


def report_ack_counters(d):
    return [p[1] for p in d.ac.received if p[2] == 0x10 and p[3] == 0x8A]


async def cs_z35zkew_boot(d):
    # 00 4C is not answered, the report after it must still be acknowledged with its own counter
    assert d.count("Not answering 00 4C") == 1
    assert d.count("Report has unknown field") == 0
    assert report_ack_counters(d) == d.ac.report_counters
    assert d.count("Outside temperature not available") == 1
    assert d.count("out of range") == 0
    assert d.count("initialized") == 1
    assert d.climate.target_temperature == 22

    # A field after a long one is read from the right place
    d.ac.unsolicited(0x10, 0x0A, data_payload([LONG_FIELD, (0x31, 50)]))
    await asyncio.sleep(1)
    assert d.climate.target_temperature == 25
    assert d.count("Report has unknown field") == 0
    assert report_ack_counters(d) == d.ac.report_counters

    # 00 4A after a command, then the report
    d.client.climate_command(d.keys["AC"], custom_fan_mode="4")
    await asyncio.sleep(0.6)
    assert d.count("Not answering 00 4A") == 1
    assert d.climate.custom_fan_mode == "4"
    assert report_ack_counters(d) == d.ac.report_counters

    await nanoex_and_preset(d)

    # A command the AC does not accept is logged
    d.ac.answer(d.ac.sets[-1], 0x10, 0x88, [0x03, *d.ac.sets[-1][7:-1]])
    await asyncio.sleep(0.3)
    assert d.count("AC did not accept the command (status 03)") == 1


async def revert_before_report(d):
    # The report of a command comes late, reverting a switch or select before it must still be sent
    d.client.switch_command(d.keys["NanoeX"], True)
    await asyncio.sleep(0.3)
    d.client.switch_command(d.keys["NanoeX"], False)
    await asyncio.sleep(2.5)
    assert [s[14] for s in d.ac.sets] == [0x45, 0x42]
    assert d.ac.state[0x33] == 0x42
    assert not d.states[d.keys["NanoeX"]].state

    d.client.select_command(d.keys["Vertical swing"], "up")
    await asyncio.sleep(0.3)
    d.client.select_command(d.keys["Vertical swing"], "center")
    await asyncio.sleep(2.5)
    assert [s[14] for s in d.ac.sets[2:]] == [0x41, 0x43]
    assert d.ac.state[0xA4] == 0x43
    assert d.states[d.keys["Vertical swing"]].state == "center"


async def lost_command(d):
    d.client.climate_command(d.keys["AC"], target_temperature=24)
    await asyncio.sleep(0.6)  # The last packet is the ack of the report now
    received = len(d.ac.received)
    d.ac.lose = 1
    d.client.climate_command(d.keys["AC"], target_temperature=26)
    await asyncio.sleep(0.1)
    d.ac.unsolicited(0x01, 0x01)  # A ping is no answer to the command
    d.client.climate_command(d.keys["AC"], custom_fan_mode="4")  # Waits for the answer to the first one
    d.client.climate_command(d.keys["AC"], custom_fan_mode="5")  # Replaces it
    await asyncio.sleep(2)
    sets = [p for p in d.ac.received[received:] if p[2] == 0x10 and p[3] == 0x08]
    assert len(sets) == 3
    assert sets[0] == sets[1]  # The same packet again
    assert d.ac.state[0x31] == 52 and d.ac.state[0xA0] == 0x36
    assert d.climate.target_temperature == 26 and d.climate.custom_fan_mode == "5"


async def slow_answers(d):
    received = len(d.ac.received)
    d.ac.answer_delay = 0.75  # Longer than RESPONSE_TIMEOUT: the first command is sent and answered twice
    d.client.climate_command(d.keys["AC"], target_temperature=24)
    await asyncio.sleep(0.1)
    d.client.climate_command(d.keys["AC"], custom_fan_mode="5")  # Waits for the first answer
    while len(sets := [p for p in d.ac.received[received:] if p[2] == 0x10 and p[3] == 0x08]) < 2:
        await asyncio.sleep(0.01)
    d.ac.lose = 1  # The fan command gets lost, the second answer to the first command arrives after it
    await asyncio.sleep(4)
    sets = [p for p in d.ac.received[received:] if p[2] == 0x10 and p[3] == 0x08]
    assert sets[0] == sets[1] and sets[2] == sets[3] and sets[2] != sets[1]
    assert d.ac.lose == 0 and d.ac.state[0xA0] == 0x36
    assert d.climate.target_temperature == 24 and d.climate.custom_fan_mode == "5"


async def command_never_answered(d):
    received = len(d.ac.received)
    d.ac.lose = 1000
    d.client.climate_command(d.keys["AC"], mode=ClimateMode.COOL)
    await asyncio.sleep(4)
    kinds = [(p[2], p[3]) for p in d.ac.received[received:]]
    assert kinds == [(0x10, 0x08)] * 4 + [(0x10, 0x09)]
    assert d.count("giving up") == 1
    assert d.climate.mode == ClimateMode.HEAT  # The real state again


async def rejected_command(d):
    d.ac.reject = True
    d.client.climate_command(d.keys["AC"], mode=ClimateMode.COOL)
    d.client.switch_command(d.keys["NanoeX"], True)
    await asyncio.sleep(1.5)
    assert len(d.ac.rejected) == 2
    assert d.climate.mode == ClimateMode.HEAT
    assert not d.states[d.keys["NanoeX"]].state


async def ac_restart(d):
    d.ac.no_session = True
    d.ac.send(bytes([0x66, 0x08, 0x00, 0x01, 0x01, 0x90]))
    await asyncio.sleep(11.5)
    assert d.count("starting the handshake over") == 1
    assert not d.states[d.keys["Connection"]].state
    assert not d.ac.no_session
    await asyncio.sleep(14)
    assert d.count("initialized") == 2
    assert d.states[d.keys["Connection"]].state
    d.client.climate_command(d.keys["AC"], target_temperature=24)
    await asyncio.sleep(0.6)
    assert d.ac.state[0x31] == 48


async def sync_with_session(d):
    # A sync packet alone does not end a working session
    d.ac.send(SYNC_ANSWER)
    await asyncio.sleep(4)
    assert d.ac.count(0x00, 0x09) == 1
    assert d.ac.count(0x10, 0x09) == 2


async def setpoint_limits(d):
    for offset, target, raw in ((3, 16, 32), (-5, 30, 60), (0, (73 - 32) / 1.8, 46)):
        d.client.number_command(d.keys["Offset"], offset)
        await asyncio.sleep(0.2)
        d.client.climate_command(d.keys["AC"], target_temperature=target)
        await asyncio.sleep(0.6)
        assert d.ac.state[0x31] == raw, (offset, target, d.ac.state[0x31])


async def short_silence(d):
    # The AC misses a few polls, the session goes on
    d.ac.send(SYNC_ANSWER)
    d.ac.silent_until = asyncio.get_running_loop().time() + 5
    await asyncio.sleep(7)
    assert d.count("starting the handshake over") == 0
    assert d.ac.count(0x00, 0x09) == 1


async def power_reports(d):
    d.ac.unsolicited(0x10, 0x0A, data_payload([(0x80, 0x31), (0xB0, 0x43)]))
    await asyncio.sleep(0.3)
    assert d.climate.mode == ClimateMode.OFF and d.climate.action == ClimateAction.OFF
    d.ac.unsolicited(0x10, 0x0A, data_payload([(0x80, 0x30)]))
    await asyncio.sleep(0.5)
    assert d.climate.mode == ClimateMode.HEAT and d.climate.action == ClimateAction.HEATING


async def command_during_handshake(d):
    assert d.count("initialized") == 0
    d.client.climate_command(d.keys["AC"], target_temperature=24)
    await asyncio.sleep(0.3)
    assert d.count("Not connected to the AC yet") == 1
    assert not d.ac.sets


async def handshake_retry(d):
    assert d.count("Handshake did not finish, starting over") == 1
    assert_start_state(d)


def configured(ac, **options):
    for key, value in options.items():
        setattr(ac, key, value)
    return ac


TESTS = [
    (standard_unit, lambda: FakeAC(STANDARD), {}),
    (variant_unit, lambda: configured(FakeAC(VARIANT), ping_in_handshake=True), {}),
    # An extra key before 0xBB moves the temperatures to other offsets
    (unexpected_layout, lambda: FakeAC(VARIANT, QUERY_KEYS[:12] + [0x99] + QUERY_KEYS[12:]), {}),
    (joined_packets, lambda: configured(FakeAC(STANDARD), joined=True), {}),
    # 297 bytes in total, as on a real unit
    (long_handshake_answer, lambda: configured(FakeAC(STANDARD), handshake_10_length=290), {}),
    (sync_during_handshake, lambda: configured(FakeAC(STANDARD), sync_answers=3), {"allowed": ("Resending",)}),
    (
        cs_z35zkew_boot,
        lambda: configured(
            FakeAC(STANDARD),
            handshake_10_length=290,
            after_handshake_15=[(0x00, 0x4C), (0x10, 0x0A, data_payload(CS_Z35ZKEW_REPORT))],
            after_command=[(0x00, 0x4A)],
            state={**START, 0xBE: 0x7E},
        ),
        {"allowed": ("Correcting shifted",)},
    ),
    (revert_before_report, lambda: configured(FakeAC(STANDARD), report_delay=1.4), {}),
    (lost_command, lambda: FakeAC(STANDARD), {"allowed": ("Resending",)}),
    (slow_answers, lambda: FakeAC(STANDARD), {"allowed": ("Resending",)}),
    (command_never_answered, lambda: FakeAC(STANDARD), {"allowed": ("Resending",)}),
    (rejected_command, lambda: FakeAC(STANDARD), {}),
    (ac_restart, lambda: FakeAC(STANDARD), {"allowed": ("Resending", "Correcting shifted")}),
    (sync_with_session, lambda: FakeAC(STANDARD), {}),
    (short_silence, lambda: FakeAC(STANDARD), {"allowed": ("Resending",)}),
    (setpoint_limits, lambda: FakeAC(STANDARD), {}),
    (power_reports, lambda: FakeAC(STANDARD), {}),
    (command_during_handshake, lambda: FakeAC(STANDARD), {"wait": 5}),
    # Silent until after the first handshake gave up, about 20 s after the start
    (
        handshake_retry,
        lambda: configured(FakeAC(STANDARD), silent_until=asyncio.get_running_loop().time() + 22),
        {"allowed": ("Resending",), "wait": 50},
    ),
]


async def run(test, make_ac, options):
    device = await Device().start(make_ac(), options.get("wait", 25))
    try:
        await test(device)
        device.check_clean(options.get("allowed", ()))
    except AssertionError:
        print("\n".join(device.logs))
        raise
    finally:
        await device.stop()


def main():
    logging.getLogger("aioesphomeapi").setLevel(logging.CRITICAL)
    subprocess.run([sys.executable, "-m", "esphome", "-q", "compile", CONFIG], check=True, stdout=subprocess.DEVNULL)
    for test, make_ac, options in TESTS:
        if sys.argv[1:] and test.__name__ not in sys.argv[1:]:
            continue
        asyncio.run(run(test, make_ac, options))
        print(f"PASS {test.__name__}", flush=True)


if __name__ == "__main__":
    main()
