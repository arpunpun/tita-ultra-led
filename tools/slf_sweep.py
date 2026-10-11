#!/usr/bin/env python3
# §106f throwaway probe: stream gear_P_charge frames AND sweep CO5300 0x45 read
# framings via ~SLF from the same serial session (port open resets device —
# everything must happen inside ONE connection).
import sys, time, threading
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import inject_scenarios as isc
import hud_simulator as hs
import serial

PORT = '/dev/cu.usbmodem101'
# sweep8: hdr=03 gave FE EE at dcs=04 (vs FF/EE floating elsewhere) — could be a
# REAL response. Discriminate: does the returned value change with dcs? Vary dummy.
COMBOS = [(0x03, 4, 8, 0x0A), (0x03, 4, 8, 0x45), (0x03, 4, 0, 0x45),
          (0x03, 4, 9, 0x45), (0x03, 4, 10, 0x45), (0x03, 4, 4, 0x45),
          (0x03, 4, 16, 0x45)]
HOLD = 4.0

ser = serial.Serial(PORT, 115200, timeout=0.05)
stop = threading.Event()
rx_lines = []

def reader():
    buf = b''
    while not stop.is_set():
        chunk = ser.read(256)
        if not chunk:
            continue
        buf += chunk
        while b'\n' in buf:
            line, buf = buf.split(b'\n', 1)
            s = line.decode('utf-8', 'replace').strip()
            if s:
                rx_lines.append(s)
                print('<', s, flush=True)

rt = threading.Thread(target=reader, daemon=True)
rt.start()

print('[sweep] waiting 8 s after port-open reset', flush=True)
time.sleep(8)

gen = isc.SCENARIOS['gear_P_charge']()
try:
    first = next(gen)
except StopIteration:
    sys.exit('scenario empty')

def send(st, tx):
    st = dict(st)
    st['timeStamp'] = int(time.time())
    cfg = isc.TPMS_CFG or hs.default_tpms_cfg()
    ser.write(hs.ENVELOPE + hs.pack_frame(hs.mux_tpms(st, cfg, tx)))

tx = 0
t_next = time.monotonic()
t_start = time.monotonic()
for ci, (cmd, am, dm, dcs) in enumerate(COMBOS):
    msg = '~SLF=%x,%d,%d,%x\n' % (cmd, am, dm, dcs)
    print('>>> %s' % msg.strip(), flush=True)
    ser.write(msg.encode()); ser.flush()
    win_end = time.monotonic() + HOLD
    while time.monotonic() < win_end:
        try:
            st = next(gen)
        except StopIteration:
            st = first
        send(st, tx); tx += 1
        t_next += 0.1
        dt = t_next - time.monotonic()
        if dt > 0:
            time.sleep(dt)
        else:
            t_next = time.monotonic()
# keep streaming a bit so the last combo logs samples too
t_end = time.monotonic() + 5
while time.monotonic() < t_end:
    send(first, tx); tx += 1
    time.sleep(0.1)
stop.set()
time.sleep(0.2)
ser.close()
slrd = [l for l in rx_lines if 'SLRD' in l or 'SLGATE' in l]
print('[done] frames=%d slrd/gate lines=%d' % (tx, len(slrd)))
for l in slrd[:64]:
    print('   ', l)
