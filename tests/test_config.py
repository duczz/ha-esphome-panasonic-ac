"""Tests which configurations are accepted. Needs a venv with ESPHome:

    python tests/test_config.py
"""

from pathlib import Path
import subprocess
import sys
import tempfile

COMPONENTS = Path(__file__).parent.parent / "components"

CONFIG = """
esphome:
  name: config-test
esp32:
  board: esp32-c3-devkitm-1
logger:
external_components:
  - source:
      type: local
      path: {components}
    components: [panasonic_ac]
uart:
  tx_pin: GPIO21
  rx_pin: GPIO20
  baud_rate: {baud_rate}
  parity: {parity}
  stop_bits: {stop_bits}
climate:
  - platform: panasonic_ac
    type: {type}
    name: AC
    nanoex_switch:
      name: nanoeX
      {switch}
"""

DEFAULTS = {"baud_rate": 9600, "parity": "EVEN", "stop_bits": 1, "type": "cnt", "switch": ""}

# (changed values, expected error or None)
TESTS = [
    ({}, None),
    ({"type": "wlan"}, None),
    ({"baud_rate": 115200}, "requires baud rate 9600"),
    ({"parity": "NONE"}, "requires parity EVEN"),
    ({"stop_bits": 2}, "requires 1 stop bits"),
    ({"switch": "inverted: true"}, "Inverted is not supported"),
]

if __name__ == "__main__":
    for changes, error in TESTS:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "config.yaml"
            path.write_text(CONFIG.format(components=COMPONENTS.resolve(), **{**DEFAULTS, **changes}))
            result = subprocess.run(
                [sys.executable, "-m", "esphome", "config", path], capture_output=True, text=True, check=False
            )
        output = " ".join((result.stdout + result.stderr).split())
        assert (result.returncode == 0) == (error is None), output
        assert error is None or error in output, output
        print(f"PASS {changes}", flush=True)
