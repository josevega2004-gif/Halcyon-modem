// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Halcyon contributors
//
// halcyon-station -- the self-contained station: the C++ modem, the sound
// card and the keying line in one binary.  No Python console, no browser, no
// network.  A radio with an audio path (the RS-918's USB audio, an IC-7200's
// built-in codec, an analog transceiver) is all the hardware this needs.
//
//   make -C cpp station
//   ./cpp/build/halcyon-station --list-devices
//   ./cpp/build/halcyon-station --receive 10
//   ./cpp/build/halcyon-station --send "cq cq de N0CALL" --ptt vox
//
// The DSP lives in station_engine.hpp, shared with halcyon-station-gui.

#include "station_engine.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace station_engine;

namespace {

struct Options {
  std::string send_text;
  double receive_seconds = 0.0;
  std::string in_device;
  std::string out_device;
  std::string ptt_kind = "none";  // none | vox | serial
  std::string serial_port;
  bool serial_invert = false;
  std::string serial_line = "rts";
  int rate = 48000;
  int mcs = 4;
  double tx_gain = 0.5;
  double rx_gain = 1.0;
  double lead_s = 0.4;
  double tail_s = 0.6;
  bool list_devices = false;
  bool selftest = false;
  std::string data;         // table file (passed to the Modem)
  std::string rx_wav;       // decode a WAV instead of the sound card
};

// ------------------------------------------------------------------- usage
void usage() {
  std::puts(
      "usage: halcyon-station [options]\n"
      "  --send TEXT            transmit TEXT once at the chosen rung\n"
      "  --receive SECONDS      capture and try to decode for SECONDS\n"
      "  --rx-wav PATH          decode a WAV capture instead of the sound card\n"
      "  --list-devices         print the ALSA capture/playback devices and exit\n"
      "  --selftest             round-trip a frame through the DSP, no hardware\n"
      "options:\n"
      "  --device-in NAME       capture device (default: the system default)\n"
      "  --device-out NAME      playback device (default: the system default)\n"
      "  --ptt KIND             none | vox | serial (default none)\n"
      "  --serial-port PATH     serial PTT device (/dev/ttyUSB0)\n"
      "  --ptt-line rts|dtr     which line serial PTT drives (default rts)\n"
      "  --serial-invert        assert-low keying\n"
      "  --rate HZ              sound-card rate (default 48000)\n"
      "  --mcs N                rung index (default 4)\n"
      "  --tx-gain G            0..1 transmit level (default 0.5)\n"
      "  --rx-gain G            receive level (default 1)\n"
      "  --lead SECONDS         pre-key delay (default 0.4)\n"
      "  --tail SECONDS         post-audio delay (default 0.6)\n"
      "  --data PATH            table file (default: cpp/data/wide.bin)\n");
}

bool parse_args(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto value = [&](const char* name) -> const char* {
      std::string prefix(name);
      if (a.rfind(prefix + "=", 0) == 0) return a.c_str() + prefix.size() + 1;
      if (i + 1 < argc) return argv[++i];
      std::fprintf(stderr, "halcyon-station: %s needs a value\n", name);
      return nullptr;
    };
    if (a == "--help" || a == "-h") { usage(); return false; }
    else if (a == "--list-devices") o->list_devices = true;
    else if (a == "--selftest") o->selftest = true;
    else if (a == "--send") { const char* v = value("--send"); if (!v) return false; o->send_text = v; }
    else if (a == "--receive") { const char* v = value("--receive"); if (!v) return false; o->receive_seconds = std::atof(v); }
    else if (a == "--rx-wav") { const char* v = value("--rx-wav"); if (!v) return false; o->rx_wav = v; }
    else if (a == "--device-in") { const char* v = value("--device-in"); if (!v) return false; o->in_device = v; }
    else if (a == "--device-out") { const char* v = value("--device-out"); if (!v) return false; o->out_device = v; }
    else if (a == "--ptt") { const char* v = value("--ptt"); if (!v) return false; o->ptt_kind = v; }
    else if (a == "--serial-port") { const char* v = value("--serial-port"); if (!v) return false; o->serial_port = v; }
    else if (a == "--ptt-line") { const char* v = value("--ptt-line"); if (!v) return false; o->serial_line = v; }
    else if (a == "--serial-invert") o->serial_invert = true;
    else if (a == "--rate") { const char* v = value("--rate"); if (!v) return false; o->rate = std::atoi(v); }
    else if (a == "--mcs") { const char* v = value("--mcs"); if (!v) return false; o->mcs = std::atoi(v); }
    else if (a == "--tx-gain") { const char* v = value("--tx-gain"); if (!v) return false; o->tx_gain = std::atof(v); }
    else if (a == "--rx-gain") { const char* v = value("--rx-gain"); if (!v) return false; o->rx_gain = std::atof(v); }
    else if (a == "--lead") { const char* v = value("--lead"); if (!v) return false; o->lead_s = std::atof(v); }
    else if (a == "--tail") { const char* v = value("--tail"); if (!v) return false; o->tail_s = std::atof(v); }
    else if (a == "--data") { const char* v = value("--data"); if (!v) return false; o->data = v; }
    else {
      std::fprintf(stderr, "halcyon-station: unknown argument %s\n\n", a.c_str());
      usage();
      return false;
    }
  }
  return true;
}

// -------------------------------------------------------------- device list
void print_devices() {
  std::printf("%-28s  %-30s  %s\n", "DEVICE", "NAME", "TYPE");
  for (const AudioDevice& d : list_devices()) {
    std::printf("%-28s  %-30s  %s\n", d.name.c_str(), d.description.c_str(), d.kind.c_str());
  }
}

// ---------------------------------------------------------------- selftest
// Round-trip a frame through the DSP with no hardware: build a waveform,
// upconvert it, downconvert it again, and decode.  The same path a real QSO
// takes, minus the radio.
int selftest(const std::string& data) {
  halcyon::Modem modem(data);
  auto built = modem.build("selftest de halcyon station", 4);
  std::vector<double> audio = upconvert(built.wave, 48000, 0.5);
  std::vector<halcyon::cpx> back = downconvert(audio, 48000, 1.0);
  halcyon::Result res = modem.receive(back);
  std::printf("selftest: sent %zu samples, captured %zu, decoded \"%s\" (ok=%d)\n",
              built.wave.size(), back.size(), res.payload.c_str(), (int)res.ok);
  return res.ok && res.payload == "selftest de halcyon station" ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (!parse_args(argc, argv, &o)) return o.list_devices || o.selftest ? 0 : 2;
  if (o.list_devices) { print_devices(); return 0; }
  if (o.selftest) return selftest(o.data);
  if (o.send_text.empty() && o.receive_seconds <= 0.0 && o.rx_wav.empty()) {
    usage();
    return 2;
  }
  if (o.rate < 8000) {
    std::fprintf(stderr, "halcyon-station: --rate %d is too low\n", o.rate);
    return 2;
  }

  try {
    halcyon::Modem modem(o.data);
    if (o.mcs < 0 || o.mcs >= modem.rung_count()) {
      std::fprintf(stderr, "halcyon-station: --mcs %d out of range (0..%d)\n", o.mcs,
                   modem.rung_count() - 1);
      return 2;
    }

    // The keying line, when asked for.
    std::unique_ptr<SerialPtt> ptt;
    if (o.ptt_kind == "serial") {
      if (o.serial_port.empty()) {
        std::fprintf(stderr, "halcyon-station: --ptt serial needs --serial-port\n");
        return 2;
      }
      ptt = std::make_unique<SerialPtt>(o.serial_port, o.serial_line, o.serial_invert);
    } else if (o.ptt_kind != "none" && o.ptt_kind != "vox") {
      std::fprintf(stderr, "halcyon-station: unknown PTT %s (none, vox, serial)\n",
                   o.ptt_kind.c_str());
      return 2;
    }
    SerialPtt null_ptt;
    SerialPtt& key_line = ptt ? *ptt : null_ptt;

    // --------------------------------------------------------- receive path
    if (!o.rx_wav.empty()) {
      int rate = 0;
      std::vector<double> audio = read_wav_mono(o.rx_wav, &rate);
      std::vector<halcyon::cpx> rx = downconvert(audio, rate, o.rx_gain);
      halcyon::Result res = modem.receive(rx);
      if (!res.header_ok) {
        std::fprintf(stderr, "halcyon-station: no frame decoded\n");
        return 1;
      }
      std::printf("%s\n", res.payload.c_str());
      std::fprintf(stderr, "snr %.1f dB, cfo %.1f Hz\n", res.snr_db, res.cfo_hz);
      return res.ok ? 0 : 1;
    }

    if (o.receive_seconds > 0.0) {
      PcmStream cap;
      cap.open_capture(o.in_device, o.rate);
      int rate = static_cast<int>(cap.actual_rate());
      std::vector<double> audio = cap.record(o.receive_seconds, rate);
      cap.close();
      std::vector<halcyon::cpx> rx = downconvert(audio, rate, o.rx_gain);
      halcyon::Result res = modem.receive(rx);
      if (!res.header_ok) {
        std::fprintf(stderr, "halcyon-station: no frame in %.1f s of air\n", o.receive_seconds);
        return 1;
      }
      std::printf("%s\n", res.payload.c_str());
      std::fprintf(stderr, "snr %.1f dB, cfo %.1f Hz\n", res.snr_db, res.cfo_hz);
      return res.ok ? 0 : 1;
    }

    // ------------------------------------------------------------ send path
    auto built = modem.build(o.send_text, o.mcs);
    PcmStream play;
    play.open_playback(o.out_device, o.rate);
    int rate = static_cast<int>(play.actual_rate());
    std::vector<double> audio = upconvert(built.wave, rate, o.tx_gain);
    key_line.key(true);
    ::usleep(static_cast<unsigned>(o.lead_s * 1e6));
    play.play(audio);
    ::usleep(static_cast<unsigned>(o.tail_s * 1e6));
    key_line.key(false);
    play.close();
    std::fprintf(stderr,
                 "halcyon-station: %s at rung %d, %.2f s of audio, %d blocks\n",
                 o.send_text.c_str(), o.mcs, audio.size() / static_cast<double>(rate),
                 built.blocks);
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "halcyon-station: %s\n", e.what());
    return 1;
  }
}