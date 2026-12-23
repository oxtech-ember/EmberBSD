#!/usr/bin/env python3
"""Check the memory range and the list of the kernel code in internal RAM."""
from pathlib import Path
import re

arch = Path(__file__).resolve().parents[1]


def number(name, text):
    return int(re.search(name + r'[\s=]+(0x[0-9a-f]+)', text)[1], 16)


conf = (arch / 'conf/ESP_MOSAICO_COMMON').read_text()
radio = (arch / 'espressif/esp_wifi_os.c').read_text()
start = number('RISCV_FAST_TEXT', conf)
end = start + number('RISCV_FAST_TEXT_SIZE', conf)
assert start % 64 == 0 and start < end
board = (arch / 'dts/esp-mosaico-common.dtsi').read_text()
sram, size = (int(x, 16) for x in re.search(
    r'display_sram: sram@2f\w+ \{.*?reg = <(0x\w+) (0x\w+)>', board, re.S).groups())
# The firmware, the pool of the radio, the display and this code, in this order.
assert number('ESPWIFI_POOL_BASE', radio) >= 0x2f030000
assert number('ESPWIFI_POOL_BASE', radio) + number('ESPWIFI_POOL_SIZE', radio) <= sram
assert size >= 2 * 32 * 480 * 2 and sram + size <= start
assert end <= 0x2f07afb0, 'the mask ROM owns the memory above'
# The chip configuration also starts in QEMU, which does not have this memory.
assert 'RISCV_FAST_TEXT' not in (arch / 'conf/ESP32S31').read_text()

text = re.sub(r'/\*.*?\*/', '', (arch / 'conf/esp32s31.fasttext').read_text(), flags=re.S)
lines = [line.strip() for line in text.splitlines() if line.strip()]
assert lines and len(set(lines)) == len(lines)
for line in lines:
    match = re.fullmatch(r'\*([A-Za-z0-9_]+\.o)\((\.text(?:\.[A-Za-z0-9_.]+)?)\)', line)
    assert match, line
    # This code runs before the copy, and this object is one large section.
    assert match[1] not in ('locore.o', 'espwifi.o'), line

script = (arch / 'conf/kern.ldscript').read_text()
# The first pattern that matches gets the section.
assert script.index('esp32s31.fasttext') < script.index('*(.text.*)')
print('internal RAM range and %d code sections passed' % len(lines))
