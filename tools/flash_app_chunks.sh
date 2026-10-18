#!/bin/bash
# Temporary bench flash helper (app-partition chunked swap), created this session.
# Exit code of each esptool call is authoritative (see 2026-10-18 lesson: grepping
# esptool output masks fatal errors and fakes "21/21").
set -u
cd /Users/arpunpun/Project/tita_ultra_led || exit 2
export PYTHONPATH="$HOME/.platformio/packages/tool-esptoolpy"
START="${START:-0}"
END="${END:-20}"
for i in $(seq "$START" "$END"); do
  l1=$(printf "\\$(printf '%03o' $((97 + i / 26)))")
  l2=$(printf "\\$(printf '%03o' $((97 + i % 26)))")
  f="/tmp/fwchunks/chunk_${l1}${l2}"
  [ -f "$f" ] || { echo "chunk $i MISSING"; exit 1; }
  addr=$(printf "0x%x" $((0x10000 + i * 131072)))
  if python3 -m esptool --chip esp32s3 -p /dev/cu.usbmodem101 -b 460800 --before default_reset --after no_reset write_flash --no-compress "$addr" "$f" > "/tmp/fwchunks/log_$i.txt" 2>&1; then
    echo "chunk $i @ $addr OK"
  else
    echo "chunk $i @ $addr FAILED"; tail -4 "/tmp/fwchunks/log_$i.txt"; exit 1
  fi
done
echo "DONE $START..$END"
