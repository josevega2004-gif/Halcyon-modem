"""Whole-burst loss against burst length on a fading path.

Selective-repeat ARQ only helps when a burst arrives and a *few* of its blocks
fail; a burst whose preamble is lost, or whose header is lost, costs every block
it was carrying.  That failure rate needs to be known before per-block losses are
paid attention to, and it is a different question from the block error rate:
a long burst has more blocks, so a fixed block error rate means more block
losses per burst, while an acquisition or tracking failure that depends on
duration grows with the burst length instead of staying flat.

This measures the two separately, at several seed values, with either receiver:

    python -m halcyon.burstlength --kind poor --snr 30 16
    python -m halcyon.burstlength --kind poor --snr 16 --rx cpp

Whole-burst loss is reported so the failure modes can be told apart:
``lost_header`` (the header CRC never passed on any allowed repeat -- which is
also what a burst that was never found looks like), and ``clean`` (everything
decoded on the first look, which is what ARQ would keep).

The trace below is the point of the table.  ``every_loss_on_first_block`` and
``every_loss_on_last_block`` count the seeds where the block failures start at
block 0 / at the final block.  A loss that begins at the first block is a
preamble-, CFO- or header-side failure (it does not care how long the payload
is); a loss that collects at the end is the timing/Doppler drift of a long
burst; anything else is a deep fade landing mid-burst.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import tempfile

import numpy as np

from .channel import make_channel
from .frame import chunk_bits
from .modem import Modem
from .ofdm import Phy

# The rung the README's fading section measures: QPSK 1/4 L2, 8-symbol blocks.
RUNG = 2


def _blocks_per_burst(frames: int) -> int:
    return min(frames, 12)   # MAX_BLOCKS


def _rx_cpp(wave: np.ndarray, binary: str, data: str) -> dict:
    """C++ receiver on one capture.  Parsed leniently: a garbage payload puts
    raw bytes in the JSON ``text`` field, which breaks a strict json.loads."""
    iq = np.empty(2 * wave.size, dtype="<f4")
    iq[0::2] = wave.real
    iq[1::2] = wave.imag
    with tempfile.NamedTemporaryFile(suffix=".f32", delete=False) as fh:
        path = fh.name
    try:
        iq.tofile(path)
        args = [binary, "rx", "--in", path] + (["--data", data] if data else [])
        out = subprocess.run(args, capture_output=True, text=True).stdout
    finally:
        os.unlink(path)
    line = out.strip().splitlines()[-1] if out.strip() else "{}"
    import re

    m = re.search(r'"blocks_ok":\[([^\]]*)\]', line)
    return {
        # The C++ JSON carries no explicit sync flag and reports ok:false with
        # an empty block list when nothing was decoded, so "decoded nothing"
        # is the only failure the two receivers can be compared on; the
        # header rows below therefore count header losses *and* sync losses.
        "sync_ok": True,
        "header_ok": '"header_ok":true' in line,
        "blocks_ok": [b == "true" for b in m.group(1).split(",") if b] if m else [],
    }


def _rx_python(modem: Modem, wave: np.ndarray) -> dict:
    res = modem.receive(wave)
    return {
        "sync_ok": bool(res.sync_ok),
        "header_ok": bool(res.header_ok),
        "blocks_ok": [bool(b) for b in np.atleast_1d(res.blocks_ok)] if res.header_ok else [],
    }


def measure(kind: str, snr: float, frames: int, seeds: int, rx: str = "python",
            cpp_bin: str = "cpp/build/halcyon-modem", cpp_data: str = "cpp/data/wide.bin") -> dict:
    phy = Phy()
    modem = Modem(phy)
    cap = chunk_bits(phy, RUNG)
    lost_sync = lost_header = clean = 0
    block_fail = block_total = 0
    per_block_fail = np.zeros(frames, dtype=int)
    for seed in range(seeds):
        rng = np.random.default_rng(1000 + seed)
        tx, nb = modem.build(rng.integers(0, 256, frames * cap // 8, dtype=np.uint8).tobytes(), RUNG, seq=seed)
        wave = make_channel(kind, snr, seed=seed, bandwidth_hz=phy.bandwidth_hz)(tx)
        got = _rx_cpp(wave, cpp_bin, cpp_data) if rx == "cpp" else _rx_python(modem, wave)
        if not got["sync_ok"]:
            lost_sync += 1
            block_fail += nb
            block_total += nb
            continue
        if not got["header_ok"]:
            lost_header += 1
            block_fail += nb
            block_total += nb
            continue
        ok = got["blocks_ok"][:nb]
        clean += all(ok)
        block_fail += nb - sum(ok)
        block_total += nb
        for b, good in enumerate(ok):
            per_block_fail[b] += not good
    return {
        "kind": kind,
        "snr_db": snr,
        "rx": rx,
        "blocks": _blocks_per_burst(frames),
        "seeds": seeds,
        "lost_sync": lost_sync,
        "lost_header": lost_header,
        "clean": clean,
        "block_fail": int(block_fail),
        "block_total": int(block_total),
        "first_block_loss": int(per_block_fail[0]),
        "last_block_loss": int(per_block_fail[-1]),
        "per_block_fail": per_block_fail.tolist(),
        "payload_s": frames * phy.syms_per_block * phy.sym_len / phy.fs,
    }


def table(rows: list[dict]) -> str:
    out = [
        "| path | S/N dB | rx | blocks/burst | payload s | sync lost | header lost | clean | block losses |",
        "|---|---:|---|---:|---:|---:|---:|---:|---:|",
    ]
    for r in rows:
        out.append(
            f"| {r['kind']} | {r['snr_db']:.0f} | {r['rx']} | {r['blocks']} | {r['payload_s']:.2f} "
            f"| {r['lost_sync']}/{r['seeds']} | {r['lost_header']}/{r['seeds']} | {r['clean']}/{r['seeds']} "
            f"| {r['block_fail']}/{r['block_total']} |"
        )
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Whole-burst loss against burst length")
    ap.add_argument("--kind", default="poor", choices=["awgn", "good", "moderate", "poor"])
    ap.add_argument("--snr", type=float, nargs="+", default=[30.0, 16.0])
    ap.add_argument("--seeds", type=int, default=32)
    ap.add_argument("--blocks", type=int, nargs="+", default=[6, 12])
    ap.add_argument("--rx", default="python", choices=["python", "cpp"])
    ap.add_argument("--json", help="also write the rows here")
    args = ap.parse_args(argv)
    rows = []
    for snr in args.snr:
        for frames in args.blocks:
            r = measure(args.kind, snr, frames, args.seeds, args.rx)
            rows.append(r)
            print(table([r]).splitlines()[-1].replace("| ", "  ").replace(" |", ""), flush=True)
    print()
    print(table(rows))
    if args.json:
        with open(args.json, "w") as fh:
            json.dump(rows, fh, indent=1)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
