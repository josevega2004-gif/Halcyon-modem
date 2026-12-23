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
// The DSP mirrors halcyon/ssb.py exactly: DC removal, polyphase resample to
// the 12 kHz baseband, Hilbert analytic signal on receive; real part, polyphase
// interpolate and the TX gain on transmit.  The parity target is the Python
// front end on the same captures, not another implementation.

#include "halcyon.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

#include <alsa/asoundlib.h>
#include <asm-generic/ioctls.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace {

using halcyon::cpx;

constexpr double kFs = 12000.0;  // the modem's baseband rate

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
  std::string data;          // table file (passed to the Modem)
  std::string rx_wav;  // decode a WAV instead of the sound card (test path)
};

// ------------------------------------------------------------------ errors
struct StationError : std::runtime_error {
  explicit StationError(const std::string& what) : std::runtime_error(what) {}
};

// ---------------------------------------------------------------------- FFT
// A iterative radix-2 FFT, sized to the next power of two.  The station only
// uses it for the Hilbert transform of one capture, so clarity beats speed.
class Fft {
 public:
  explicit Fft(std::size_t n) : n_(n) {}

  // In-place radix-2 Cooley-Tukey.  The station transforms one capture at a
  // time, so a direct twiddle computation is honest and clear.
  void run(std::vector<cpx>& a) const {
    std::size_t n = a.size();
    // bit reversal
    for (std::size_t i = 1, j = 0; i < n; ++i) {
      std::size_t bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
      std::size_t half = len >> 1;
      for (std::size_t i = 0; i < n; i += len) {
        for (std::size_t k = 0; k < half; ++k) {
          cpx w = twiddle(k, static_cast<int>(len));
          cpx u = a[i + k];
          cpx v = a[i + k + half] * w;
          a[i + k] = u + v;
          a[i + k + half] = u - v;
        }
      }
    }
  }

  static cpx twiddle(std::size_t k, int len) {
    double angle = -2.0 * M_PI * static_cast<double>(k) / static_cast<double>(len);
    return std::polar(1.0, angle);
  }

 private:
  std::size_t n_;
};

std::size_t next_pow2(std::size_t n) {
  std::size_t p = 1;
  while (p < n) p <<= 1;
  return p;
}

// Analytic signal via the FFT: zero the negative frequencies, double the
// positive ones.  This is the same construction scipy.hilbert uses.
std::vector<cpx> hilbert(const std::vector<double>& x) {
  std::size_t n = x.size();
  if (n == 0) return {};
  std::size_t m = next_pow2(n);
  std::vector<cpx> a(m, cpx(0.0, 0.0));
  for (std::size_t i = 0; i < n; ++i) a[i] = cpx(x[i], 0.0);
  Fft fft(m);
  fft.run(a);
  // bins: DC at 0, positives doubled up to just below Nyquist.
  for (std::size_t k = 1; k < m - k; ++k) a[k] *= 2.0;
  // inverse: conjugate, run, conjugate, scale.
  for (cpx& v : a) v = std::conj(v);
  fft.run(a);
  std::vector<cpx> z(n);
  for (std::size_t i = 0; i < n; ++i) z[i] = std::conj(a[i]) / static_cast<double>(m);
  return z;
}

// ------------------------------------------------------------- resampling
// Polyphase windowed-sinc resampler for the integer ratios the station uses
// (48k<->12k).  upsampling by U then downsampling by D, Kaiser window.
class PolyResample {
 public:
  PolyResample(int up, int down, int taps_per_phase = 16)
      : up_(up), down_(down) {
    int taps = taps_per_phase * down;
    if (taps % 2 == 0) ++taps;
    double cutoff = 1.0 / std::max(up, down);
    filters_.resize(taps);
    double sum = 0.0;
    for (int i = 0; i < taps; ++i) {
      double t = i - (taps - 1) / 2.0;
      double sinc = (t == 0.0) ? 1.0 : std::sin(M_PI * cutoff * t) / (M_PI * t);
      // Kaiser window, beta 5: good stopband for audio.
      double r = (2.0 * i) / (taps - 1) - 1.0;
      double win = std::cyl_bessel_i(0, 5.0 * std::sqrt(std::max(0.0, 1.0 - r * r))) /
                   std::cyl_bessel_i(0, 5.0);
      filters_[i] = sinc * win * cutoff * up_;
      sum += filters_[i];
    }
    for (double& v : filters_) v /= sum;  // unity gain in the passband
    taps_ = taps;
  }

  std::vector<double> run(const std::vector<double>& x) const {
    if (up_ == down_) return x;
    // Naive but honest: the input is zero-stuffed by up_, filtered by the
    // prototype, and read out every down_ samples.  The zero-stuffed taps
    // contribute nothing, so the skip keeps it to the real work.
    std::vector<double> y;
    long total = static_cast<long>(x.size()) * up_;
    for (long n = 0; n * down_ < total; ++n) {
      long m = n * down_;
      double acc = 0.0;
      for (int k = 0; k < taps_; ++k) {
        long idx = m - k;
        if (idx < 0 || idx % up_ != 0) continue;
        long i = idx / up_;
        if (i >= static_cast<long>(x.size())) continue;
        acc += filters_[k] * x[i];
      }
      y.push_back(acc);
    }
    return y;
  }

 private:
  int up_, down_, taps_;
  std::vector<double> filters_;
};

std::vector<double> resample(const std::vector<double>& x, int rate_in, int rate_out) {
  if (rate_in == rate_out) return x;
  int g = std::gcd(rate_in, rate_out);
  return PolyResample(rate_out / g, rate_in / g).run(x);
}

// ------------------------------------------------------------------- audio
struct PcmStream {
  snd_pcm_t* handle = nullptr;

  ~PcmStream() { close(); }

  void open_capture(const std::string& device, int rate) {
    open(device.empty() ? "default" : device.c_str(), rate, SND_PCM_STREAM_CAPTURE);
  }
  void open_playback(const std::string& device, int rate) {
    open(device.empty() ? "default" : device.c_str(), rate, SND_PCM_STREAM_PLAYBACK);
  }

  void open(const char* device, int rate, snd_pcm_stream_t dir) {
    unsigned int r = static_cast<unsigned int>(rate);
    int err = snd_pcm_open(&handle, device, dir, 0);
    if (err < 0) {
      throw StationError(std::string("alsa: cannot open ") + device + ": " + snd_strerror(err));
    }
    snd_pcm_hw_params_t* params = nullptr;
    snd_pcm_hw_params_alloca(&params);
    snd_pcm_hw_params_any(handle, params);
    snd_pcm_hw_params_set_access(handle, params, SND_PCM_ACCESS_RW_INTERLEAVED);
    snd_pcm_hw_params_set_format(handle, params, SND_PCM_FORMAT_S16_LE);
    snd_pcm_hw_params_set_channels(handle, params, 1);
    err = snd_pcm_hw_params_set_rate_near(handle, params, &r, nullptr);
    if (err < 0) {
      std::string msg = std::string("alsa: rate ") + std::to_string(rate) + " on " + device +
                        ": " + snd_strerror(err);
      snd_pcm_close(handle);
      handle = nullptr;
      throw StationError(msg);
    }
    err = snd_pcm_hw_params(handle, params);
    if (err < 0) {
      std::string msg = std::string("alsa: params on ") + device + ": " + snd_strerror(err);
      snd_pcm_close(handle);
      handle = nullptr;
      throw StationError(msg);
    }
    actual_rate_ = r;
    if (r != static_cast<unsigned int>(rate)) {
      std::fprintf(stderr,
                   "halcyon-station: %s runs at %u Hz, not %d\n", device, r, rate);
    }
    snd_pcm_prepare(handle);
  }

  unsigned int actual_rate() const { return actual_rate_; }

  std::vector<double> record(double seconds, int rate) {
    if (!handle) throw StationError("alsa: no capture stream");
    std::vector<double> out;
    std::size_t want = static_cast<std::size_t>(seconds * rate) + 4096;
    std::vector<int16_t> buf(4096);
    out.reserve(want);
    while (out.size() < want) {
      snd_pcm_sframes_t got = snd_pcm_readi(handle, buf.data(), buf.size());
      if (got == -EPIPE) {
        int err = snd_pcm_prepare(handle);
        if (err < 0) {
          throw StationError(std::string("alsa: prepare after xrun: ") + snd_strerror(err));
        }
        continue;
      }
      if (got < 0) throw StationError(std::string("alsa: read: ") + snd_strerror((int)got));
      if (got == 0) {
        std::fprintf(stderr, "halcyon-station: capture returned 0 frames; check the input device and its recording level\n");
        ::usleep(100000);
        continue;
      }
      for (snd_pcm_sframes_t i = 0; i < got; ++i) {
        out.push_back(buf[i] / 32768.0);
      }
    }
    out.resize(std::min(out.size(), want));
    return out;
  }

  void play(const std::vector<double>& audio, int rate) {
    if (!handle) throw StationError("alsa: no playback stream");
    std::vector<int16_t> buf;
    buf.reserve(audio.size());
    for (double v : audio) {
      double c = std::clamp(v, -1.0, 1.0);
      buf.push_back(static_cast<int16_t>(std::lround(c * 32767.0)));
    }
    std::size_t sent = 0;
    const int16_t* p = buf.data();
    while (sent < buf.size()) {
      snd_pcm_sframes_t n = snd_pcm_writei(handle, p + sent, buf.size() - sent);
      if (n == -EPIPE) { snd_pcm_prepare(handle); continue; }
      if (n < 0) throw StationError(std::string("alsa: write: ") + snd_strerror((int)n));
      sent += static_cast<std::size_t>(n);
    }
    (void)rate;
  }

  void close() {
    if (handle) {
      snd_pcm_drain(handle);
      snd_pcm_close(handle);
      handle = nullptr;
    }
  }

 private:
  unsigned int actual_rate_ = 0;
};

// ---------------------------------------------------------------------- PTT
class SerialPtt {
 public:
  SerialPtt() = default;

  explicit SerialPtt(const std::string& port, const std::string& line, bool invert)
      : invert_(invert), line_(line) {
    int fd = ::open(port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
      throw StationError("serial: cannot open " + port + ": " + std::strerror(errno));
    }
    fd_ = fd;
    termios t{};
    if (::tcgetattr(fd_, &t) != 0) {
      ::close(fd_);
      throw StationError("serial: tcgetattr failed on " + port);
    }
    t.c_cflag |= (CRTSCTS == 0) ? 0 : 0;  // leave flow control alone
    ::cfsetispeed(&t, B9600);
    ::cfsetospeed(&t, B9600);
    t.c_cflag |= CLOCAL;
    ::tcsetattr(fd_, TCSANOW, &t);
    // Start with the line released.
    key(false);
  }

  ~SerialPtt() {
    if (fd_ >= 0) {
      key(false);
      ::close(fd_);
    }
  }

  void key(bool on) const {
    if (fd_ < 0) return;
    int cmd = TIOCMSET;
    int status = 0;
    if (::ioctl(fd_, TIOCMGET, &status) != 0) return;
    bool want = on != invert_;
    if (line_ == "dtr") {
      status = want ? (status | TIOCM_DTR) : (status & ~TIOCM_DTR);
    } else {
      status = want ? (status | TIOCM_RTS) : (status & ~TIOCM_RTS);
    }
    ::ioctl(fd_, cmd, &status);
    ::usleep(20000);
  }

  void set_line(const std::string& line) { line_ = line; }

 private:
  int fd_ = -1;
  bool invert_ = false;
  std::string line_ = "rts";
};

// A default-constructed SerialPtt has no port, so keying it is a no-op: the
// vox and none backends need no line at all (VOX keys from the audio itself).
void ptt_key(const SerialPtt& ptt, bool on) { ptt.key(on); }

// --------------------------------------------------------------------- DSP
std::vector<cpx> downconvert(const std::vector<double>& audio, int rate, double rx_gain) {
  std::vector<double> a(audio);
  if (a.empty()) return {};
  double mean = 0.0;
  for (double v : a) mean += v;
  mean /= static_cast<double>(a.size());
  for (double& v : a) v = (v - mean) * rx_gain;
  std::vector<double> z12 = resample(a, rate, static_cast<int>(kFs));
  return hilbert(z12);
}

std::vector<double> upconvert(const std::vector<cpx>& wave, int rate, double tx_gain) {
  if (wave.empty()) return {};
  std::vector<double> re(wave.size());
  for (std::size_t i = 0; i < wave.size(); ++i) re[i] = wave[i].real();
  std::vector<double> audio = resample(re, static_cast<int>(kFs), rate);
  double peak = 0.0;
  for (double v : audio) peak = std::max(peak, std::fabs(v));
  if (peak > 0.0) {
    for (double& v : audio) v = v / peak * tx_gain;
  }
  return audio;
}

// ---------------------------------------------------------------- WAV read
// The test path: decode a recorded WAV instead of touching the sound card.
// Stereo files are averaged to mono, exactly like halcyon.ssb.read_wav.
std::vector<double> read_wav_mono(const std::string& path, int* rate) {
  std::ifstream f(path, std::ios::binary);
  if (!f) throw StationError("cannot read " + path);
  // RIFF/WAVE chunk walk.
  char tag[4];
  f.read(tag, 4);
  if (std::memcmp(tag, "RIFF", 4) != 0) throw StationError(path + " is not a RIFF file");
  f.seekg(8, std::ios::cur);  // past the chunk size and the "WAVE" form type
  bool found_fmt = false;
  uint16_t format = 0, channels = 0;
  uint32_t sample_rate = 0, bits = 0;
  std::streampos data_pos = -1;
  std::streamsize data_size = 0;
  while (f) {
    char id[4];
    uint32_t size = 0;
    f.read(id, 4);
    if (!f) break;
    f.read(reinterpret_cast<char*>(&size), 4);
    if (std::memcmp(id, "fmt ", 4) == 0) {
      std::vector<uint8_t> fmt(size);
      f.read(reinterpret_cast<char*>(fmt.data()), size);
      if (size >= 16) {
        format = fmt[0] | (fmt[1] << 8);
        channels = fmt[2] | (fmt[3] << 8);
        sample_rate = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | (fmt[7] << 24);
        bits = fmt[14] | (fmt[15] << 8);
      }
      found_fmt = true;
    } else if (std::memcmp(id, "data", 4) == 0) {
      data_pos = f.tellg();
      data_size = size;
      break;
    } else {
      f.seekg(size + (size % 2), std::ios::cur);
    }
  }
  if (!found_fmt || data_pos < 0) throw StationError(path + " has no fmt or data chunk");
  f.seekg(data_pos);
  std::vector<uint8_t> raw(data_size);
  f.read(reinterpret_cast<char*>(raw.data()), data_size);
  *rate = sample_rate;
  std::vector<double> out;
  if (format == 1 && bits == 16) {
    std::size_t frames = data_size / (2 * channels);
    out.resize(frames);
    for (std::size_t i = 0; i < frames; ++i) {
      double acc = 0.0;
      for (unsigned c = 0; c < channels; ++c) {
        int16_t s = static_cast<int16_t>(raw[2 * (i * channels + c)] |
                                         (raw[2 * (i * channels + c) + 1] << 8));
        acc += s / 32768.0;
      }
      out[i] = acc / channels;
    }
  } else if (format == 1 && bits == 8) {
    out.reserve(data_size);
    for (uint8_t b : raw) out.push_back((b - 128) / 128.0);
  } else if (format == 3 || (format == 0xFFFE && bits == 32)) {
    // float32 (extensible marks format 3 as well); average channels.
    std::size_t frames = data_size / (4 * channels);
    out.resize(frames);
    for (std::size_t i = 0; i < frames; ++i) {
      float acc = 0.0f;
      for (unsigned c = 0; c < channels; ++c) {
        float v;
        std::memcpy(&v, raw.data() + 4 * (i * channels + c), 4);
        acc += v;
      }
      out[i] = acc / channels;
    }
  } else {
    throw StationError(path + ": unsupported WAV format " + std::to_string(format) + "/" +
                       std::to_string(bits));
  }
  return out;
}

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
      "  --data PATH             table file (default: cpp/data/wide.bin)\n"
      "  --mcs N                rung index (default 4)\n"
      "  --tx-gain G            0..1 transmit level (default 0.5)\n"
      "  --rx-gain G            receive level (default 1)\n"
      "  --lead SECONDS         pre-key delay (default 0.4)\n"
      "  --tail SECONDS         post-audio delay (default 0.6)\n");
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
    else if (a == "--data") { const char* v = value("--data"); if (!v) return false; o->data = v; }
    else if (a == "--mcs") { const char* v = value("--mcs"); if (!v) return false; o->mcs = std::atoi(v); }
    else if (a == "--tx-gain") { const char* v = value("--tx-gain"); if (!v) return false; o->tx_gain = std::atof(v); }
    else if (a == "--rx-gain") { const char* v = value("--rx-gain"); if (!v) return false; o->rx_gain = std::atof(v); }
    else if (a == "--lead") { const char* v = value("--lead"); if (!v) return false; o->lead_s = std::atof(v); }
    else if (a == "--tail") { const char* v = value("--tail"); if (!v) return false; o->tail_s = std::atof(v); }
    else {
      std::fprintf(stderr, "halcyon-station: unknown argument %s\n\n", a.c_str());
      usage();
      return false;
    }
  }
  return true;
}

// -------------------------------------------------------------- device list
void list_devices() {
  void **hints = nullptr, **h = nullptr;
  int err = snd_device_name_hint(-1, "pcm", &hints);
  if (err < 0) {
    std::fprintf(stderr, "alsa: device hints failed: %s\n", snd_strerror(err));
    return;
  }
  std::printf("%-28s  %-30s  %s\n", "DEVICE", "NAME", "TYPE");
  for (h = hints; *h != nullptr; ++h) {
    const char* name = snd_device_name_get_hint(*h, "NAME");
    const char* io = snd_device_name_get_hint(*h, "IOID");
    const char* desc = snd_device_name_get_hint(*h, "DESC");
    if (name) {
      std::printf("%-28s  %-30s  %s\n", name, desc ? desc : "", io ? io : "");
    }
    if (name) free((void*)name);
    if (io) free((void*)io);
    if (desc) free((void*)desc);
  }
  snd_device_name_free_hint(hints);
}

// ---------------------------------------------------------------- selftest
// Round-trip a frame through the DSP with no hardware: build a waveform,
// upconvert it, downconvert it again, and decode.  The same path a real QSO
// takes, minus the radio.
int selftest(const std::string& data) {
  halcyon::Modem modem(data);
  auto built = modem.build("selftest de halcyon station", 4);
  std::vector<double> audio = upconvert(built.wave, 48000, 0.5);
  std::vector<cpx> back = downconvert(audio, 48000, 1.0);
  halcyon::Result res = modem.receive(back);
  std::printf("selftest: sent %zu samples, captured %zu, decoded \"%s\" (ok=%d)\n",
              built.wave.size(), back.size(), res.payload.c_str(), (int)res.ok);
  return res.ok && res.payload == "selftest de halcyon station" ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (!parse_args(argc, argv, &o)) return o.list_devices || o.selftest ? 0 : 2;
  if (o.list_devices) { list_devices(); return 0; }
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
    SerialPtt null_ptt;
    SerialPtt& key_line = ptt ? *ptt : null_ptt;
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

    // --------------------------------------------------------- receive path
    if (!o.rx_wav.empty()) {
      int rate = 0;
      std::vector<double> audio = read_wav_mono(o.rx_wav, &rate);
      std::vector<cpx> rx = downconvert(audio, rate, o.rx_gain);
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
      std::vector<double> audio = cap.record(o.receive_seconds, cap.actual_rate());
      int rate = static_cast<int>(cap.actual_rate());
      // Record at the device's real rate even when --rate was a wish.
      if (rate != o.rate) {
        std::fprintf(stderr, "halcyon-station: captured at %d Hz\n", rate);
      }
      cap.close();
      std::vector<cpx> rx = downconvert(audio, rate, o.rx_gain);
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
    ptt_key(key_line, true);
    ::usleep(static_cast<unsigned>(o.lead_s * 1e6));
    play.play(audio, rate);
    ::usleep(static_cast<unsigned>(o.tail_s * 1e6));
    ptt_key(key_line, false);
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