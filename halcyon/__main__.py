"""``python -m halcyon <bench|ui|host>``: the console entry points as module targets."""

from __future__ import annotations

import sys

USAGE = """usage: python -m halcyon <command> [options]

  bench   thresholds / rate / goodput / compliance measurements
  burstlength  whole-burst loss against burst length on a fading path
  ui      the loopback console and host service
  host    the host-mode service PAT and VarAC dial

Everything after the command is passed to that tool unchanged, e.g.
``python -m halcyon bench --mode goodput --channel moderate``.
"""

COMMANDS = {
    "bench": "halcyon.bench",
    "burstlength": "halcyon.burstlength",
    "ui": "halcyon.ui",
    "host": "halcyon.host",
}


def main(argv: list[str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    if not argv or argv[0] in ("-h", "--help", "help"):
        print(USAGE)
        return 0 if argv else 2
    target = COMMANDS.get(argv[0])
    if target is None:
        print(f"unknown command {argv[0]!r}\n", file=sys.stderr)
        print(USAGE, file=sys.stderr)
        return 2
    # Hand over to the tool's own CLI with the command removed, so its option
    # parser (and its --help) behave exactly as they do when run directly.
    import runpy

    sys.argv = [f"-m {target}", *argv[1:]]
    runpy.run_module(target, run_name="__main__", alter_sys=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
