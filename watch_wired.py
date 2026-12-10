"""Scratch harness: wait for enp1s0 carrier, then run the 384 kHz feed test.

Pacing diagnostics live in :mod:`halcyon.pacing` (and are covered by
``tests/test_pacing.py``); this file only decides *when* to transmit, refuses to
do so unless the traffic goes over copper, and reports what the run measured.

Transmits only after carrier is present, the route to the radio has moved to
enp1s0, and the radio answers over copper.
"""

import fcntl
import os
import subprocess
import sys
import time

import numpy as np

from halcyon.pacing import RateTrace, TimingSock, pacing_report

IF, IP = "enp1s0", "10.0.0.2"
WAIT = float(os.environ.get("WIRED_WAIT", "3600"))
FS_TEST, TONE = 384_000, 5000.0
T0 = time.monotonic()


def log(msg):
    print(f"[{time.monotonic() - T0:7.1f}s] {msg}", flush=True)


def notify(title, body, urgency="normal"):
    """Post a desktop notification; True if the helper accepted it."""
    import shutil

    if not shutil.which("notify-send"):
        log("notify: notify-send is not installed, result stays in this log")
        return False
    env = dict(os.environ)
    env.setdefault("DBUS_SESSION_BUS_ADDRESS",
                   f"unix:path=/run/user/{os.getuid()}/bus")
    try:
        res = subprocess.run(
            ["notify-send", "--app-name=Halcyon", f"--urgency={urgency}",
             "--expire-time=0", title, body],
            env=env, capture_output=True, text=True, timeout=15)
    except Exception as exc:  # noqa: BLE001 - notification must never kill the run
        log(f"notify failed: {exc}")
        return False
    if res.returncode:
        log(f"notify failed: notify-send exit {res.returncode} "
            f"{res.stderr.strip()}")
        return False
    log("notify posted")
    return True


def sh(*a):
    return subprocess.run(a, capture_output=True, text=True).stdout.strip()


def carrier():
    try:
        return open(f"/sys/class/net/{IF}/carrier").read().strip()
    except OSError:
        return "n/a"


def operstate():
    try:
        return open(f"/sys/class/net/{IF}/operstate").read().strip()
    except OSError:
        return "n/a"


def route_dev():
    r = sh("ip", "route", "get", IP).split()
    return r[r.index("dev") + 1] if "dev" in r else "?"


def addr():
    return sh("ip", "-br", "addr", "show", IF).strip() or "(none)"


def take_lock():
    """Exclusive lock so a second watcher can never key the test twice."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        ".watch_wired.lock")
    fh = open(path, "w")
    try:
        fcntl.flock(fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        print("another watcher holds the lock; refusing to run "
              "(nothing transmitted)", flush=True)
        sys.exit(3)
    fh.write(f"{os.getpid()} {time.strftime('%H:%M:%S')}\n")
    fh.flush()
    return fh


def clip():
    """0.2 s silence, 1.0 s tone, 0.5 s silence, 1.0 s tone, 0.2 s silence."""

    def seg(secs, amp):
        n = int(FS_TEST * secs)
        if amp == 0:
            return np.zeros(n, dtype=np.complex64)
        t = np.arange(n) / FS_TEST
        return (amp * np.exp(2j * np.pi * TONE * t)).astype(np.complex64)

    return np.concatenate([seg(0.2, 0), seg(1.0, 0.5), seg(0.5, 0),
                           seg(1.0, 0.5), seg(0.2, 0)])


def watch():
    log(f"watching {IF} for carrier (up to {WAIT:.0f}s); route now {route_dev()}")
    last = carrier()
    last_note = 0.0
    while time.monotonic() - T0 < WAIT:
        c = carrier()
        if c != last:
            log(f"carrier={c} operstate={operstate()} route={route_dev()} "
                f"addr={addr()}")
            last = c
        if c == "1":
            return True
        if time.monotonic() - last_note > 120:
            log(f"still no carrier (operstate={operstate()}, route={route_dev()})")
            last_note = time.monotonic()
        time.sleep(0.25)

    log(f"NO CARRIER after {WAIT:.0f}s; nothing transmitted")
    notify(f"Halcyon: no wired link after {WAIT / 3600:.0f} h",
           f"{IF} never reported carrier, so the 384 kHz test was not run and "
           f"nothing was transmitted. Route to the radio is still {route_dev()}.")
    return False


def run_test():
    import halcyon.hl2 as h

    iq = clip()
    log(f"=== {FS_TEST // 1000} kHz over {IF}: clip {iq.size / FS_TEST:.3f}s, "
        f"drive 4, 14.074 MHz ===")
    radio = h.HermesLite(IP, rate=FS_TEST, freq_hz=14_074_000.0, receivers=1,
                         drive=4)
    radio.open()
    try:
        time.sleep(0.8)
        log(f"route just before keying: {route_dev()}")
        sock = TimingSock(radio._sock)      # _run_tx reads _sock per frame
        radio._sock = sock
        trace = RateTrace(radio)
        trace.start()
        first = len(sock.sample())
        rx0, tx0 = radio.rx_frames, radio.tx_frames
        started = time.monotonic()
        airtime = radio.transmit(iq, FS_TEST, timeout=20)
        wall = time.monotonic() - started
        # Snapshot before the trace stops: PTT is down again by now, so the idle
        # control frames that follow would otherwise be timed and counted as if
        # they were part of the burst.
        sends = sock.sample()[first:]
        frames, rx = radio.tx_frames - tx0, radio.rx_frames - rx0
        trace.stop()
        report = pacing_report(sends, trace.samples, wall=wall, airtime=airtime,
                               frames=frames, rate=FS_TEST,
                               clip_s=iq.size / FS_TEST)
        for line in report:
            log(line)
        log(f"rx during keying {rx} ({rx / wall:.0f}/s) ptt "
            f"{radio.status()['ptt']} err {radio.last_error!r} "
            f"route after {route_dev()}")

        time.sleep(0.3)
        hist = radio.recent(4.0)
        n = int(FS_TEST * 0.010)
        t = np.arange(n) / FS_TEST
        ref = np.exp(-2j * np.pi * TONE * t)
        env = np.array([abs(np.dot(hist[i:i + n], ref)) / n
                        for i in range(0, hist.size - n, n)])
        leak = (f"leakage peak {env.max():.4g} median {np.median(env):.4g} "
                f"90th {np.percentile(env, 90):.4g}")
        log(leak)
        thr = 0.5 * np.percentile(env, 90)
        log("envelope: " + "".join(
            "9" if v > thr else ("." if v > 0.2 * thr else " ") for v in env))
        notify("Halcyon: 384 kHz over copper finished",
               "\n".join(report[:4] + [leak]))
    except Exception as exc:  # noqa: BLE001 - report, never die silently
        log(f"ERROR during the 384 kHz test: {exc!r}")
        notify("Halcyon: 384 kHz test failed", str(exc), "critical")
        raise
    finally:
        radio.key(False)
        radio.close()


def main():
    _GUARD = take_lock()  # noqa: F841 - held for the process lifetime
    if not watch():
        return 0
    log("carrier present; waiting for NetworkManager and the route")
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline and route_dev() != IF:
        time.sleep(0.5)
    log(f"addr={addr()}")
    log(f"route={sh('ip', 'route', 'get', IP)}")
    if route_dev() != IF:
        log("ABORT: route to the radio did not move to enp1s0; nothing transmitted")
        notify("Halcyon: wired link up but route did not move",
               f"{IF} has carrier, but the radio route is still on {route_dev()}. "
               f"Nothing was transmitted.\naddr: {addr()}", "critical")
        return 0
    ping = sh("ping", "-c", "3", "-W", "1", "-I", IF, IP)
    ok = " 0% packet loss" in ping
    log("ping via %s: %s" % (IF, ping.splitlines()[-2]
                             if len(ping.splitlines()) > 1 else ping))
    if not ok:
        log("ABORT: radio not reachable over copper; nothing transmitted")
        notify("Halcyon: radio unreachable over copper",
               f"{IF} is up and the route moved, but {IP} did not answer. "
               f"Nothing was transmitted.", "critical")
        return 0
    run_test()
    log("DONE")
    return 0


if __name__ == "__main__":
    sys.exit(main())
