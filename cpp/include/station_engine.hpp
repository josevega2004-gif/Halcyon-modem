// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Halcyon contributors
//
// The station engine: the DSP and hardware seams both halcyon-station (the
// CLI) and halcyon-station-gui (the window) run on.  Everything here mirrors
// halcyon/ssb.py -- the DC removal, polyphase resample, Hilbert analytic
// signal, TX gain -- so the parity target stays the Python front end on the
// same captures.  The window must not grow a second copy of this math.

#pragma once

#include "halcyon.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

#include <alsa/asoundlib.h>
#include <asm-generic/ioctls.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace station_engine {

using halcyon::cpx;

constexpr double kFs = 12000.0;  // the modem's baseband rate

struct StationError : std::runtime_error {
  explicit StationError(const std::string& what) : std::runtime_error(what) {}
};

// ---------------------------------------------------------------------- FFT
// An iterative radix-2 FFT sized to a power of two, used for the Hilbert
// transform of one capture at a time; clarity beats speed here.
class Fft {
 public:
  explicit Fft(std::size_t n) : n_(n) {}

  void run(std::vector<cpx>& a) const {
    std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {  // bit reversal
      std::size_t bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
      std::size_t half = len >> 1;
      for (std::size_t i = 0; i < n; i += len) {
        for (std::size_t k = 0; k < half; ++k) {
          double angle = -2.0 * M_PI * static_cast<double>(k) / static_cast<double>(len);
          cpx w = std::polar(1.0, angle);
          cpx u = a[i + k];
          cpx v = a[i + k + half] * w;
          a[i + k] = u + v;
          a[i + k + half] = u - v;
        }
      }
    }
  }

 private:
  std::size_t n_;
};

inline std::size_t next_pow2(std::size_t n) {
  std::size_t p = 1;
  while (p < n) p <<= 1;
  return p;
}

// Analytic signal via the FFT: zero the negative frequencies, double the
// positive ones -- the same construction scipy.hilbert uses.
inline std::vector<cpx> hilbert(const std::vector<double>& x) {
  std::size_t n = x.size();
  if (n == 0) return {};
  std::size_t m = next_pow2(n);
  std::vector<cpx> a(m, cpx(0.0, 0.0));
  for (std::size_t i = 0; i < n; ++i) a[i] = cpx(x[i], 0.0);
  Fft fft(m);
  fft.run(a);
  for (std::size_t k = 1; k < m - k; ++k) a[k] *= 2.0;
  for (cpx& v : a) v = std::conj(v);
  fft.run(a);
  std::vector<cpx> z(n);
  for (std::size_t i = 0; i < n; ++i) z[i] = std::conj(a[i]) / static_cast<double>(m);
  return z;
}

// ------------------------------------------------------------- resampling
// Polyphase windowed-sinc resampler for the integer ratios the station uses
// (48k<->12k): upsample by up_, filter, downsample by down_.
class PolyResample {
 public:
  PolyResample(int up, int down, int taps_per_phase = 16) : up_(up), down_(down) {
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
    // The input is zero-stuffed by up_, filtered, and read out every down_.
    // The zero-stuffed taps contribute nothing, so the skip keeps it honest.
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

inline std::vector<double> resample(const std::vector<double>& x, int rate_in, int rate_out) {
  if (rate_in == rate_out) return x;
  int g = std::gcd(rate_in, rate_out);
  return PolyResample(rate_out / g, rate_in / g).run(x);
}

// --------------------------------------------------------------------- DSP
// Real receiver audio -> complex 12 kHz baseband: DC removal first (a card's
// offset would sit at bin zero, outside the carriers but inside the noise
// estimate), then resample, then the Hilbert transform.
inline std::vector<cpx> downconvert(const std::vector<double>& audio, int rate, double rx_gain) {
  std::vector<double> a(audio);
  if (a.empty()) return {};
  double mean = 0.0;
  for (double v : a) mean += v;
  mean /= static_cast<double>(a.size());
  for (double& v : a) v = (v - mean) * rx_gain;
  std::vector<double> z12 = resample(a, rate, static_cast<int>(kFs));
  return hilbert(z12);
}

// Complex baseband -> real audio at the card rate: the baseband is one-sided
// (carriers start at 246 Hz), so the real part is a clean audio signal.
inline std::vector<double> upconvert(const std::vector<cpx>& wave, int rate, double tx_gain) {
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

// ------------------------------------------------------------------- audio
struct PcmStream {
  snd_pcm_t* handle = nullptr;
  snd_pcm_stream_t dir = SND_PCM_STREAM_PLAYBACK;

  ~PcmStream() { close(); }

  void open_capture(const std::string& device, int rate) {
    open(device.empty() ? "default" : device.c_str(), rate, SND_PCM_STREAM_CAPTURE);
  }
  void open_playback(const std::string& device, int rate) {
    open(device.empty() ? "default" : device.c_str(), rate, SND_PCM_STREAM_PLAYBACK);
  }

  void open(const char* device, int rate, snd_pcm_stream_t direction) {
    dir = direction;
    unsigned int r = static_cast<unsigned int>(rate);
    int err = snd_pcm_open(&handle, device, direction, 0);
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
      std::string msg =
          std::string("alsa: params on ") + device + ": " + snd_strerror(err);
      snd_pcm_close(handle);
      handle = nullptr;
      throw StationError(msg);
    }
    actual_rate_ = r;
    if (r != static_cast<unsigned int>(rate)) {
      std::fprintf(stderr, "halcyon: %s runs at %u Hz, not %d\n", device, r, rate);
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
        std::fprintf(stderr,
                     "halcyon: capture returned 0 frames; check the input device\n");
        ::usleep(100000);
        continue;
      }
      for (snd_pcm_sframes_t i = 0; i < got; ++i) out.push_back(buf[i] / 32768.0);
    }
    out.resize(std::min(out.size(), want));
    return out;
  }

  void play(const std::vector<double>& audio) {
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
      if (n == -EPIPE) {
        snd_pcm_prepare(handle);
        continue;
      }
      if (n < 0) throw StationError(std::string("alsa: write: ") + snd_strerror((int)n));
      sent += static_cast<std::size_t>(n);
    }
  }

  void close() {
    if (handle) {
      // Drain waits for queued audio; a capture stream has none to wait for
      // and blocking on it would hang the caller.
      if (dir == SND_PCM_STREAM_PLAYBACK) snd_pcm_drain(handle);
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
    ::cfsetispeed(&t, B9600);
    ::cfsetospeed(&t, B9600);
    t.c_cflag |= CLOCAL;
    ::tcsetattr(fd_, TCSANOW, &t);
    key(false);
  }

  ~SerialPtt() {
    if (fd_ >= 0) {
      key(false);
      ::close(fd_);
    }
  }

  // A default-constructed instance has no port, so keying it is a no-op:
  // vox and none need no line at all (VOX keys from the audio itself).
  void key(bool on) const {
    if (fd_ < 0) return;
    int status = 0;
    if (::ioctl(fd_, TIOCMGET, &status) != 0) return;
    bool want = on != invert_;
    int bit = (line_ == "dtr") ? TIOCM_DTR : TIOCM_RTS;
    status = want ? (status | bit) : (status & ~bit);
    ::ioctl(fd_, TIOCMSET, &status);
    ::usleep(20000);
  }

 private:
  int fd_ = -1;
  bool invert_ = false;
  std::string line_ = "rts";
};

// ---------------------------------------------------------------- WAV read
// The test path: decode a recorded WAV instead of touching the sound card.
// Stereo files are averaged to mono, exactly like halcyon.ssb.read_wav.
inline std::vector<double> read_wav_mono(const std::string& path, int* rate) {
  std::ifstream f(path, std::ios::binary);
  if (!f) throw StationError("cannot read " + path);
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

// ----------------------------------------------------------- device list
struct AudioDevice {
  std::string name;
  std::string description;
  std::string kind;  // Input / Output / Both / ""
};

inline std::vector<AudioDevice> list_devices() {
  std::vector<AudioDevice> out;
  void** hints = nullptr;
  int err = snd_device_name_hint(-1, "pcm", &hints);
  if (err < 0) return out;
  for (void** h = hints; *h != nullptr; ++h) {
    char* name = snd_device_name_get_hint(*h, "NAME");
    char* desc = snd_device_name_get_hint(*h, "DESC");
    char* io = snd_device_name_get_hint(*h, "IOID");
    if (name) {
      out.push_back({name, desc ? desc : "", io ? io : ""});
    }
    if (name) free(name);
    if (desc) free(desc);
    if (io) free(io);
  }
  snd_device_name_free_hint(hints);
  return out;
}

}  // namespace station_engine