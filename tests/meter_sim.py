#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""AMIS meter simulator for bench tests over a USB serial adapter (9600 8E1).

Behaves like the meter: search request SND_NKE, then an encrypted SND_UD frame every second (test key
00112233445566778899AABBCCDDEEFF). Measures whether and how fast the reading head answers with E5, and plays
fault cases. Prints a summary as JSON at the end. Optionally answers an IEC 62056-21 readout (identification,
billing data set).

  uv run --with pyserial --with cryptography tests/meter_sim.py --port /dev/ttyUSB0 --frames 30 --hold 600

Opening the port can reset the ESP (DTR/RTS are kept low, but not every adapter honours that).
"""
import argparse, json, os, struct, sys, time
import serial
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

KEY = bytes.fromhex("00112233445566778899AABBCCDDEEFF")
WRONG_KEY = bytes.fromhex("FFEEDDCCBBAA99887766554433221100")
NKE = bytes([0x10, 0x40, 0xF0, 0x30, 0x16])


def type_i(t, dst):
    yy = t.tm_year - 2000
    wd = t.tm_wday + 1  # 1 = Monday
    wk = int(time.strftime("%V", t))
    return bytes([t.tm_sec | (0x40 if dst else 0), t.tm_min, t.tm_hour | (wd << 5),
                  t.tm_mday | ((yy & 7) << 5), t.tm_mon | ((yy >> 3) << 4), wk])


def payload(ts, v):
    u = lambda x: struct.pack("<I", x)
    p = b"\x2f\x2f" + b"\x06\x6d" + ts
    p += b"\x04\x03" + u(v["a_plus"]) + b"\x04\x83\x3c" + u(v["a_minus"])
    p += b"\x84\x10\xfb\x82\x73" + u(v["r_plus"]) + b"\x84\x10\xfb\x82\xf3\x3c" + u(v["r_minus"])
    p += b"\x04\x2b" + u(v["p_plus"]) + b"\x04\xab\x3c" + u(v["p_minus"])
    p += b"\x04\xfb\x14" + u(v["q_plus"]) + b"\x04\xfb\x94\x3c" + u(v["q_minus"])
    p += b"\x04\x83\xff\x04" + struct.pack("<i", v["inkasso"])
    p += b"\x2f" * (80 - len(p))
    return p


def frame(plain, acc, c, key=KEY):
    ident, man, ver, med = b"\x00\x00\x00\x00", b"\x2d\x4c", 1, 0x0e
    iv = man + ident + bytes([ver, med]) + bytes([acc]) * 8
    enc = Cipher(algorithms.AES(key), modes.CBC(iv)).encryptor()
    data = enc.update(plain) + enc.finalize()
    body = bytes([c, 0xF0, 0x5B]) + ident + man + bytes([ver, med, acc, 0x00]) + struct.pack("<H", 0x0550) + data
    return bytes([0x68, len(body), len(body), 0x68]) + body + bytes([sum(body) & 0xFF, 0x16])


class Meter:
    def __init__(self, port):
        self.s = serial.Serial()
        self.s.port = port
        self.s.baudrate = 9600
        self.s.bytesize = 8
        self.s.parity = serial.PARITY_EVEN
        self.s.stopbits = 1
        self.s.timeout = 0
        self.s.dtr = False  # no reset / boot loader on open
        self.s.rts = False
        self.s.open()
        self.acc = 0x10
        self.fcb = False
        self.sent = 0
        self.log = []

    def send_and_wait_ack(self, data, wait=0.5):
        """Send data and collect the reply bytes until wait seconds after the last byte sent."""
        self.s.reset_input_buffer()
        t0 = time.monotonic()
        self.s.write(data)
        self.s.flush()
        t_end = time.monotonic()
        rx, first = b"", None
        while time.monotonic() - t_end < wait:
            b = self.s.read(64)
            if b:
                if first is None:
                    first = time.monotonic() - t_end
                rx += b
            time.sleep(0.002)
        return rx, first, t_end - t0

    def next_frame(self, values, key=KEY, corrupt=False, same_acc=False):
        if not same_acc:
            self.acc = (self.acc + 1) & 0xFF
            self.fcb = not self.fcb
        t = time.localtime()
        f = bytearray(frame(payload(type_i(t, bool(t.tm_isdst)), values), self.acc, 0x73 if self.fcb else 0x53, key))
        if corrupt:
            f[50] ^= 0x01
        return bytes(f)


IDENT = b"/SAT6AMIS0000000000000001\r\n"  # made-up identification
BILLING = (b"F.F(00000000)\r\n0.0.0(000000001)\r\n1.128.0(00000.020*kWh)\r\n1.8.0(0012345.678*kWh)\r\n"
           b"1.8.1(0001234.567*kWh)\r\n1.6.0(01.234*kW)(2611231445)\r\n32.7(231*V)\r\n!\r\n")


BILLING_FILE = os.environ.get("BILLING_FILE")
if BILLING_FILE:
    BILLING = open(BILLING_FILE, "rb").read()


def iec_session(m, res, timeout=90, expect_readout=False, ignore_first=0, er_first=False):
    """IEC 62056-21 mode C like the meter: 300 Bd 7E1, answer "/?!", handle break or ACK 0Z0."""
    s = m.s
    s.baudrate, s.bytesize, s.parity = 300, 7, serial.PARITY_EVEN
    s.reset_input_buffer()
    log = res.setdefault("iec", dict(requests=0, rx=[], ident_sent=0))
    t0 = time.monotonic()
    buf = b""
    state = "wait_request"
    while time.monotonic() - t0 < timeout:
        b = s.read(64)
        if b:
            buf += bytes(x & 0x7F for x in b)
        if state == "wait_request" and b"/?" in buf and b"!\r\n" in buf[buf.index(b"/?"):]:
            i = buf.index(b"/?")
            j = buf.index(b"!\r\n", i) + 3
            log["rx"].append(buf[i:j].decode("latin1"))
            log["requests"] += 1
            buf = buf[j:]
            if log["requests"] <= ignore_first:
                continue  # like the TD-351x: the first character only wakes up the IEC mode (manual 5.2.12.2)
            time.sleep(0.25)
            s.write(IDENT); s.flush()
            log["ident_sent"] += 1
            log["ident_at_s"] = round(time.monotonic() - t0, 1)
            state = "wait_option"
            t_opt = time.monotonic()
        elif state == "wait_option":
            if b"\x01B0\x03" in buf and len(buf) >= buf.index(b"\x01B0\x03") + 5:
                k = buf.index(b"\x01B0\x03")
                log["rx"].append(buf[k:k + 5].hex())
                log["result"] = "break"
                log["break_ok"] = len(buf) >= k + 5 and buf[k + 4] == (ord("B") ^ ord("0") ^ 3)
                break
            if b"\x06" in buf and b"\r\n" in buf[buf.index(b"\x06"):]:
                k = buf.index(b"\x06")
                opt = buf[k:buf.index(b"\r\n", k) + 2]
                log["rx"].append(opt.hex())
                buf = buf[k + len(opt):]
                time.sleep(0.25)
                if er_first and not log.get("er_sent"):
                    # like the real TD-3511: the first ACK is rejected with ER0007 (without parentheses)
                    blk = b"ER0007\x03"
                    bcc = 0
                    for x in blk:
                        bcc ^= x
                    s.write(b"\x02" + blk + bytes([bcc])); s.flush()
                    log["er_sent"] = round(time.monotonic() - t0, 1)
                    t_opt = time.monotonic()
                    continue
                log["ack_at"] = round(time.monotonic() - t0, 1)
                # the meter switches only if Z equals its own baud rate character '6' (manual 5.2.1)
                if len(opt) >= 3 and opt[2:3] == b"6":
                    s.baudrate = 19200
                    log["data_baud"] = 19200
                else:
                    log["data_baud"] = 300
                block = BILLING + b"\x03"
                bcc = 0
                for x in block:
                    bcc ^= x
                pe = int(os.environ.get("PARITY_ERR_EVERY", "0"))
                if er_first and pe:
                    # first character of every pe-th line with wrong parity (diagnosis of lost characters)
                    log["parity_err_lines"] = []
                    for i, ln in enumerate(block.split(b"\r\n")):
                        if i:
                            s.write(b"\r\n")
                        if i and i % pe == 0 and ln:
                            s.flush(); s.parity = serial.PARITY_ODD
                            s.write(ln[:1]); s.flush(); s.parity = serial.PARITY_EVEN
                            log["parity_err_lines"].append(i)
                            ln = ln[1:]
                        s.write(ln)
                    s.write(b"\x13"); s.flush()
                elif er_first:
                    s.write(block + b"\x13"); s.flush()  # like the real TD-3511: without STX
                else:
                    s.write(b"\x02" + block + bytes([bcc])); s.flush()
                log["billing_sent"] = len(BILLING)
                state = "wait_break"
                t_opt = time.monotonic()
            elif b"\x01B0\x03" not in buf and time.monotonic() - t_opt > 3 and b"/?" in buf:
                state = "wait_request"  # new attempt of the reading head
        elif state == "wait_break":
            if b"\x01B0\x03" in buf:
                log["result"] = "readout+break"
                break
            if time.monotonic() - t_opt > 30:
                log["result"] = "readout, no break"
                break
        time.sleep(0.01)
    else:
        log["result"] = "timeout"
    s.baudrate, s.bytesize, s.parity = 9600, 8, serial.PARITY_EVEN
    time.sleep(0.05)
    s.reset_input_buffer()
    return log.get("result")


def values_at(i):
    return dict(a_plus=12345678 + 3 * i, a_minus=2345678 + i, r_plus=345678 + i, r_minus=45678,
                p_plus=1000 + 10 * (i % 50), p_minus=0, q_plus=210, q_minus=30, inkasso=-42 + i)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/ttyUSB0")
    ap.add_argument("--label", default="dut")
    ap.add_argument("--frames", type=int, default=60, help="normal frames after the sync")
    ap.add_argument("--sync-timeout", type=float, default=150, help="max. seconds until E5 to SND_NKE")
    ap.add_argument("--out", default=None)
    ap.add_argument("--hold", type=float, default=0, help="then keep sending normal frames for this many seconds")
    ap.add_argument("--iec", choices=["off", "ident", "only"], default="off",
                    help="ident: first answer /?! like the meter, then M-Bus; only: IEC session only")
    ap.add_argument("--iec-ignore-first", type=int, default=0, help="do not answer this many /?! requests")
    ap.add_argument("--iec-er-first", action="store_true", help="answer the first ACK with ER0007")
    ap.add_argument("--then-billing", action="store_true",
                    help="then (port stays open) print READY, wait for a line on stdin, IEC session with the data set")
    a = ap.parse_args()

    m = Meter(a.port)
    res = dict(label=a.label, nke_tries=0, nke_ack_s=None, normal=dict(sent=0, ack=0, lat_ms=[]),
               faults={}, rx_before_sync=0, last_values=None, extra_bytes=[])

    if a.iec != "off":
        r = iec_session(m, res, ignore_first=a.iec_ignore_first)
        print(f"[{a.label}] IEC: {r} {json.dumps(res['iec'])}", flush=True)
        if a.iec == "only":
            out = json.dumps(res, indent=1)
            if a.out:
                open(a.out, "w").write(out)
            print(out)
            return

    # 1) search mode: SND_NKE every 2 s until E5 comes (the head may first try the serial number at 300 Bd)
    t_start = time.monotonic()
    while time.monotonic() - t_start < a.sync_timeout:
        res["nke_tries"] += 1
        rx, first, _ = m.send_and_wait_ack(NKE, wait=0.5)
        if 0xE5 in rx:
            res["nke_ack_s"] = round(time.monotonic() - t_start, 1)
            res["nke_ack_ms"] = round(first * 1000, 1) if first is not None else None
            break
        res["rx_before_sync"] += len(rx)
        time.sleep(1.5)
    if res["nke_ack_s"] is None:
        print(json.dumps(res, indent=1))
        sys.exit("no E5 to SND_NKE")
    print(f"[{a.label}] E5 to SND_NKE after {res['nke_ack_s']} s ({res['nke_tries']} tries)", flush=True)
    time.sleep(0.5)

    def one(name, data, expect_ack):
        rx, first, _ = m.send_and_wait_ack(data, wait=0.6)
        acks = rx.count(b"\xe5")
        other = bytes(x for x in rx if x != 0xE5)
        if other:
            res["extra_bytes"].append(dict(step=name, hex=other.hex()))
        ok = (acks >= 1) if expect_ack else (acks == 0)
        return acks, (round(first * 1000, 1) if first is not None else None), ok

    # 2) normal frames once per second
    i = 0
    for i in range(a.frames):
        v = values_at(i)
        acks, lat, _ = one("normal", m.next_frame(v), True)
        res["normal"]["sent"] += 1
        res["normal"]["ack"] += min(acks, 1)
        res["normal"].setdefault("seq", "")
        res["normal"]["seq"] += "1" if acks else "0"
        if acks > 1:
            res["normal"].setdefault("multi_ack", 0)
            res["normal"]["multi_ack"] += 1
        if lat is not None:
            res["normal"]["lat_ms"].append(lat)
        res["last_values"] = v
        time.sleep(max(0, 1.0 - 0.6 - 0.11))

    # 3) fault cases (each with the E5 expected per libamis / the specification)
    def fault(name, data, expect_ack, values=None):
        acks, lat, ok = one(name, data, expect_ack)
        res["faults"][name] = dict(acks=acks, lat_ms=lat, as_expected=ok, expect_ack=expect_ack)
        if values:
            res["last_values"] = values
        time.sleep(0.3)

    i += 1
    v = values_at(i)
    f = m.next_frame(v)
    fault("repeat_first", f, True, v)
    fault("repeat_same_access_number", f, True)            # lost E5 -> the meter repeats
    fault("bad_checksum", m.next_frame(values_at(i + 1), corrupt=True), False)
    fault("wrong_key", m.next_frame(values_at(i + 2), key=WRONG_KEY), True)
    fault("garbage_then_frame", b"\x00\xe5\x68\x12\x99\x10\x40" + m.next_frame(values_at(i + 3)), True, values_at(i + 3))
    f1, f2 = m.next_frame(values_at(i + 4)), m.next_frame(values_at(i + 5))
    acks, lat, _ = one("two_frames_back_to_back", f1 + f2, True)
    res["faults"]["two_frames_back_to_back"] = dict(acks=acks, expect_acks=2, as_expected=acks == 2)
    res["last_values"] = values_at(i + 5)
    time.sleep(0.4)
    # frame with a gap > 600 ms in the middle
    f = m.next_frame(values_at(i + 6))
    m.s.write(f[:40]); m.s.flush(); time.sleep(0.8)
    fault("gap_in_frame_then_rest", f[40:], False)
    # then normal again: must work at once
    for k in range(5):
        v = values_at(i + 7 + k)
        acks, lat, ok = one("recovery", m.next_frame(v), True)
        res["faults"].setdefault("recovery", dict(sent=0, ack=0))
        res["faults"]["recovery"]["sent"] += 1
        res["faults"]["recovery"]["ack"] += min(acks, 1)
        res["last_values"] = v
        time.sleep(0.3)

    lat = res["normal"]["lat_ms"]
    if lat:
        res["normal"]["lat_ms"] = dict(min=min(lat), max=max(lat), avg=round(sum(lat) / len(lat), 1))
    out = json.dumps(res, indent=1)
    print(out)
    if a.out:
        open(a.out, "w").write(out)
    # keep sending, so the values can be looked at in the web interface / REST
    t_hold = time.monotonic()
    v = dict(res["last_values"])
    v["p_plus"] = 4321
    if a.hold:
        print(f"[{a.label}] sending frames for {a.hold:.0f} s more, values: {json.dumps(v)}", flush=True)
    while time.monotonic() - t_hold < a.hold:
        m.send_and_wait_ack(m.next_frame(v), wait=0.3)
        time.sleep(0.6)

    if a.then_billing:
        print("READY", flush=True)
        sys.stdin.readline()
        res.pop("iec", None)
        r = iec_session(m, res, timeout=900, ignore_first=a.iec_ignore_first, er_first=a.iec_er_first)
        res["billing_session"] = res.pop("iec", None)
        print(f"[{a.label}] data set session: {r}", flush=True)
        # then M-Bus again until the head sends E5 again
        for _ in range(60):
            rx, _, _ = m.send_and_wait_ack(NKE, wait=0.5)
            if 0xE5 in rx:
                res["billing_session"]["mbus_again_ack"] = True
                break
            time.sleep(1.5)
        if a.out:
            open(a.out, "w").write(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
