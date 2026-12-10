# Using Halcyon with an SSB rig

Halcyon's modem runs in complex baseband at 12 kHz. `halcyon-ssb` turns that
into audio for a normal SSB transceiver, keys the radio, and turns the receiver's
audio back into baseband. It is the RF front end, not a new modem: the same
frames, ladders and thresholds apply.

This guide covers the sound card, the radio settings, PTT wiring, and the
commands. It also says plainly where the passband limits are.

## What you need

* A transceiver with SSB and a sound-card interface (the radio's USB audio, a
  SignaLink, a Digirig, an AIOC, or a plain audio cable).
* `sounddevice` for audio and `pyserial` for serial PTT. Both are optional:

  ```
  pip install 'halcyon-modem[ssb]'
  ```

  On Debian/Ubuntu the distribution packages `python3-sounddevice` and
  `python3-serial` also work.
* PTT through one of: a serial RTS/DTR line, an already-running `rigctld`, VOX,
  or manual keying (`--ptt none`).

## First checks, with no radio

```
halcyon-ssb --list-devices
halcyon-ssb --selftest
```

`--list-devices` prints the PortAudio index, channel counts and default rate for
each card; use the index or the name with `--device-in` / `--device-out`.
`--selftest` builds a frame, converts it to 48 kHz audio, converts it back, and
decodes it. It needs no sound card and no radio, and it is the first thing to
run after an upgrade.

To check the whole audio chain without transmitting:

```
halcyon-ssb --send "test de halcyon k" --tx-wav /tmp/burst.wav
halcyon-ssb --rx-wav /tmp/burst.wav
```

The second command prints the decoded text. The WAV is 48 kHz mono, 16-bit, and
can be played into the radio by any audio program if you want to test the
receiver path separately.

## Radio settings

Both stations must use the **same sideband**. The front end does not care
whether it is USB or LSB; the radio's sideband setting does the RF mapping, and
the receiver's setting undoes it.

| Setting | Value |
|---|---|
| Mode | USB (or LSB at both ends) |
| Speech processor / compression | Off |
| Noise blanker, notch, auto-notch | Off |
| AGC | Fast, or off if the radio allows it |
| TX audio bandwidth | 2.8–3.0 kHz for `wide`, 2.7 kHz for `narrow` |
| RX filter | As wide as the TX bandwidth |
| RF power | Low; this is a data mode, not a voice mode |
| VOX | Off unless `--ptt vox`; then set lead/tail generously |

Tune both stations to the same dial frequency. The modem acquires carrier
offset within ±90 Hz; a larger error is a tuning error, not something the
front end can fix.

### Passband matters

The wide profile occupies 2 742 Hz of audio, from 246 Hz to 2 988 Hz. A rig
with a 2.4 kHz SSB filter will clip the edge carriers, and no audio offset can
make a 2.7 kHz signal fit a 2.4 kHz filter. Choose the geometry to match the
radio:

| Geometry | Audio band | Fits |
|---|---:|---|
| `wide` | 246–2 988 Hz | a 2.8–3.0 kHz TX/RX filter |
| `narrow` | 246–2 848 Hz | 2.7 kHz band-plan segments (2 588 Hz at 99 %); a 2.7 kHz filter may roll off the edges |
| `robust` | 246–808 Hz | a 1 kHz or wider filter; 250–750 bps |
| `compact` | 246–738 Hz | a 1 kHz filter; 10–78 bps |
| `deep` | 246–621 Hz | a 1 kHz filter; 21–62 bps |
| `nano` | 246–481 Hz | a 1 kHz filter; 16–31 bps |

Use `--passband 300,2700` to have the front end warn when the selected geometry
does not fit the filter you actually have.

A narrow geometry is not a way to make a wide signal fit: it is a different,
slower ladder. `--geometry narrow` keeps the wide ladder's thresholds and
carries about 5 % less per mode; `compact` and `robust` have their own measured
ladders.

## PTT

### Serial line (AIOC, Digirig, homebrew)

```
halcyon-ssb --send hello --ptt serial --serial-port /dev/ttyUSB0
halcyon-ssb --send hello --ptt serial --serial-port /dev/ttyACM0 --ptt-line dtr
```

`--ptt-line` is `rts`, `dtr` or `both`; `--invert` swaps the asserted level for
interfaces wired the other way. The line is driven to the receive state at
startup and again on exit, so a failed send does not leave the radio keyed.

Add yourself to the `dialout` group if the port is not writable.

### rigctld

```
rigctld -m 3073 -r /dev/ttyUSB0 -s 115200
halcyon-ssb --send hello --ptt rigctld --rigctld 127.0.0.1:4532
```

The front end opens one rigctld session and keys through `T 1` / `T 0`. It can
also set the dial before the first key or capture:

```
halcyon-ssb --send "cq cq de n0call" --ptt rigctld --rigctld 127.0.0.1:4532 \
            --freq 14074000 --sideband usb --filter 2800
```

`--freq` is in Hz, `--sideband` is `usb` or `lsb`, and `--filter` is the rig's
passband width in Hz. The setup runs once, before the first PTT or capture. If
you key through a serial line but still want CAT setup, leave `--ptt serial`
and point `--rigctld` at a running rigctld; the two paths are independent.
`--filter` without `--sideband` keeps the mode the rig reports. Invalid or
rejected CAT commands stop the command before the transmitter is keyed.

### VOX

```
halcyon-ssb --send hello --ptt vox --lead 0.5 --tail 0.3
```

There is no hardware keying: the burst's audio trips VOX. The lead and tail are
the only controls that make this reliable, and a radio with a long VOX hang is
a poor choice for ARQ-style turnaround. Prefer serial or rigctld.

### Manual

`--ptt none` keys nothing. Use it with a radio keyed by hand, or with a
sound-card loopback for testing.

## Sending and receiving

```
# One frame of text
halcyon-ssb --send "cq cq de n0call" --ptt serial --serial-port /dev/ttyUSB0

# A binary file, repeated three times with a gap
halcyon-ssb --file message.bin --repeat 3 --gap 1.0 \
            --ptt rigctld --rigctld 127.0.0.1:4532

# Listen for five seconds and print what decodes
halcyon-ssb --receive 5 --device-in 1 --ptt none

# A narrower geometry on a 2.4 kHz filter
halcyon-ssb --geometry compact --mcs 2 --receive 10
```

If `--mcs` is omitted the front end starts at rung 4 of the selected ladder, a
middle rung that works at a modest S/N. `--snr 12` picks the fastest rung with
3 dB of margin at that channel S/N instead, using the same selector as the host
and the link layer. `--verbose` prints the mode, block count, measured S/N and
carrier offset to stderr while the payload goes to stdout.

`--receive` records a fixed window and runs the modem's acquisition over it.
For an acknowledged transfer, use the ARQ commands below; `--receive` remains
the quick one-shot check.

## ARQ sessions

`halcyon-ssb` can run a real half-duplex ARQ session over the same audio path.
A background thread captures continuously, decodes frames, reassembles blocks
and transmits ACKs; the sender waits for each window's bitmap and retransmits
only the blocks the receiver did not get. Input is paused for the whole burst,
including the TX tail, so the radio does not decode its own signal.

```
# Send text and wait for acknowledgements
halcyon-ssb --arq-send "message for the net" --ptt serial --serial-port /dev/ttyUSB0

# Send a binary file
halcyon-ssb --arq-file payload.bin --blocks 8 --ptt rigctld --rigctld 127.0.0.1:4532

# Listen with the continuous receiver and print one complete message
halcyon-ssb --arq-receive 30 --device-in 1 --ptt none
```

The sender starts at `--mcs` (or the rung selected by `--snr`) and adapts: it
climbs one rung when the receiver's reported S/N supports it, and steps down
when a window reaches `--max-attempts`. `--blocks` sets the window size, up to
the 12-block frame limit. The ACK wait is at least `--ack-timeout` and grows
with the burst and ACK airtime, so a slow rung does not time out before its
ACK can arrive.

`--arq-receive` prints a text payload to stdout, or hex for binary data, then
exits after the first complete message. For a longer session, construct
`SsbArq` directly and call `receive()` in a loop; it returns each reassembled
message as bytes. `--arq-send` reports frames, retransmitted blocks, ACKs and
mean MCS to stderr, and exits non-zero if the transfer never completes.

Only one station should transmit at a time. There is no carrier sense, no
session setup, and no authentication: the operator and the band plan decide
when the channel is free. The ARQ layer also does not fragment a message across
sequence numbers; one `send()` is one sequence of windows.

The receiver remembers recently delivered sequence numbers. If an ACK is lost
and the sender repeats a complete window, the receiver acknowledges it again
but does not deliver the payload twice. A stale partial retransmission for an
already-delivered window is acknowledged as complete and discarded.

A session end is also acknowledged. `SsbArq.end_session()` sends an EOT control
frame and returns `True` only when the peer answers with EOT-ACK; `close()`
performs that exchange before local teardown. The receiver sets `peer_closed`
only for an intentional remote EOT. `close_reason` distinguishes `"remote"`,
`"local"`, and `"local-timeout"`, while a capture failure sets `link_lost` and
`close_reason == "link-lost"`. `teardown()` remains the immediate local
cleanup: it stops the receive thread, closes the capture stream, drops queued
or partial windows, and closes PTT.

## PAT and VarAC over SSB

`halcyon-host --ssb` puts the same ARQ session behind the normal host-mode
ports, so PAT and VarAC do not need to know whether the link is simulated or on
the air:

```
halcyon-host --ssb --geometry wide --ptt serial --serial-port /dev/ttyUSB0
pat connect varahf:///N0CALL
```

PAT still dials `127.0.0.1:8300` for commands and `8301` for data. The host's
background receiver delivers bytes from the far end to every attached data
client; local writes are transmitted and are not echoed back. Use the same
`--ptt`, audio-device and level options as `halcyon-ssb`; `--mcs`, `--blocks`,
`--ack-timeout` and `--max-attempts` set the ARQ side.

`--geometry` defaults to `compact` when the host's `--bandwidth` is 500 and to
`wide` otherwise. The SSB geometry is fixed at startup, so choose it for the
radio's filter and restart the host if it changes. The simulated `--snr` and
`--channel` options are ignored in this mode.

`halcyon-switch` still starts the simulated host. Use `halcyon-host --ssb`
directly, or put those flags in the systemd unit, when the link is a radio.

## Levels

`--tx-gain` sets the peak of the transmitted audio, 0 to 1. Start at 0.5 and
watch the radio's ALC: if ALC moves, reduce the gain. The modem's waveform has
a high peak-to-average ratio, so a level that looks quiet on a meter is often
correct. `--rx-gain` scales the input before demodulation; leave it at 1.0
unless the interface is unusually quiet.

The front end normalises every burst to the same peak, so changing MCS does not
change the drive level.

## What this does not do yet

* **One transmitter at a time.** There is no carrier sense or collision
  avoidance; the operator decides when the channel is free.
* **No switch integration for SSB.** `halcyon-switch` starts the simulated
  host; use `halcyon-host --ssb` for a radio.
* **CAT setup is one-shot.** `--freq`, `--sideband` and `--filter` are applied
  once at startup; there is no ongoing frequency or mode tracking.
* **One message per CLI receive.** `--arq-receive` prints the first complete
  message and exits; the ARQ class can receive a stream of messages, but the
  command does not loop.
* **No encryption or authentication.** As with the rest of Halcyon, traffic is
  in the clear. Check your licence and band plan before transmitting.

## Troubleshooting

**`sounddevice is not installed`** — install the `ssb` extra, or the
distribution's PortAudio/sounddevice packages. On a headless machine, check
that the user can open the audio device (`arecord -l` is a quick test).

**`Invalid sample rate`** — the card does not support 48 kHz. Try
`--rate 44100`; the conversion handles any rate at or above 8 kHz.

**`cannot open serial port`** — wrong device, permissions, or another program
holding it. `--ptt-line both` is a quick way to find which line the interface
uses.

**No decode, but audio is present** — check the sideband (both ends the same),
the dial (within ±90 Hz), the filter width (see the passband table), and that
the radio is not compressing or notch-filtering the signal. `--verbose` reports
whether sync was found and what S/N the receiver measured.

**Decodes only when the signal is strong** — the default rung 4 needs about
2.6 dB channel S/N in the wide profile. Try `--mcs 2` or `--geometry compact`
for a weaker path, and remember that a 2.4 kHz filter cannot pass `wide`.
