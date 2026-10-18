#!/bin/bash
# Temporary bench helper (this session only): hardware-reset the board and read boot prints.
set -u
export PYTHONPATH="$HOME/.platformio/packages/tool-esptoolpy"
python3 -m esptool --chip esp32s3 -p /dev/cu.usbmodem101 -b 115200 --before default_reset --after hard_reset read_mac 2>&1 | tail -3
