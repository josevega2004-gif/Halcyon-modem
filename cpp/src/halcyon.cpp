// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Halcyon contributors
// Halcyon modem core, C++.
//
// The air interface is defined by the tables in halcyon_tables.hpp / wide.bin
// (generated from the Python implementation): geometry, preamble, pilot signs,
// parity-check matrices and interleaver.  The algorithms below reproduce the
// Python ones so that a frame from either end decodes at the other.

#include "halcyon.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <numeric>
#include <stdexcept>

#include "halcyon_tables.hpp"

namespace halcyon {
namespace {

constexpr double kPi = 3.14159265358979323846;

// The header field widths sum to 60: 2+2+5+6+16+8+12+5+4.  Python derives it
// the same way (sum of HEADER_FIELDS widths; frame.py's comment records that
// this once said 59), so 60 is the wire truth and the CRC covers the first
// 60 bits.
constexpr int kHeaderPayloadBits = 60;
constexpr int kHeaderInfoBits = 76;

bool debug_on() {
  static const bool on = std::getenv("HALCYON_DEBUG") != nullptr;
  return on;
}

// ---------------------------------------------------------------- small maths

void fft(std::vector<cpx>& a, bool inverse) {
  const int n = static_cast<int>(a.size());
  if (n < 2) return;
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (int len = 2; len <= n; len <<= 1) {
    const double ang = 2.0 * kPi / len * (inverse ? 1.0 : -1.0);
    const cpx wl(std::cos(ang), std::sin(ang));
    for (int i = 0; i < n; i += len) {
      cpx w(1.0, 0.0);
      for (int j = 0; j < len / 2; ++j) {
        const cpx u = a[i + j];
        const cpx v = a[i + j + len / 2] * w;
        a[i + j] = u + v;
        a[i + j + len / 2] = u - v;
        w *= wl;
      }
    }
  }
  // Unnormalised on purpose: numpy's ifft is scaled by 1/N and Phy._symbol
  // multiplies by sqrt(N) straight after, which cancels to this.
}

int next_pow2(int n) {
  int p = 1;
  while (p < n) p <<= 1;
  return p;
}

double clampd(double v, double lo, double hi) { return std::min(hi, std::max(lo, v)); }

// ---------------------------------------------------------------- CRC-16/CCITT

uint16_t crc16_of(const std::vector<uint8_t>& bits) {
  static uint16_t table[256];
  static bool ready = false;
  if (!ready) {
    for (int i = 0; i < 256; ++i) {
      uint16_t c = static_cast<uint16_t>(i << 8);
      for (int k = 0; k < 8; ++k) {
        c = (c & 0x8000) ? static_cast<uint16_t>((c << 1) ^ 0x1021)
                         : static_cast<uint16_t>(c << 1);
      }
      table[i] = c;
    }
    ready = true;
  }
  std::vector<uint8_t> data = bits;
  while (data.size() % 8) data.push_back(0);
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < data.size(); i += 8) {
    uint8_t byte = 0;
    for (int k = 0; k < 8; ++k) byte = static_cast<uint8_t>((byte << 1) | data[i + k]);
    crc = static_cast<uint16_t>((crc << 8) ^ table[((crc >> 8) ^ byte) & 0xFF]);
  }
  return crc;
}

std::vector<uint8_t> crc16_bits(const std::vector<uint8_t>& bits) {
  const uint16_t v = crc16_of(bits);
  std::vector<uint8_t> out(16);
  for (int i = 0; i < 16; ++i) out[i] = static_cast<uint8_t>((v >> (15 - i)) & 1);
  return out;
}

std::vector<uint8_t> bytes_to_bits(const std::string& s) {
  std::vector<uint8_t> out;
  out.reserve(s.size() * 8);
  for (unsigned char c : s) {
    for (int i = 7; i >= 0; --i) out.push_back(static_cast<uint8_t>((c >> i) & 1));
  }
  return out;
}

std::string bits_to_bytes(const std::vector<uint8_t>& bits) {
  std::vector<uint8_t> b = bits;
  while (b.size() % 8) b.push_back(0);
  std::string out;
  out.reserve(b.size() / 8);
  for (size_t i = 0; i < b.size(); i += 8) {
    uint8_t byte = 0;
    for (int k = 0; k < 8; ++k) byte = static_cast<uint8_t>((byte << 1) | b[i + k]);
    out.push_back(static_cast<char>(byte));
  }
  return out;
}

// --------------------------------------------------------------------- LDPC

struct Code {
  int n = 0;
  int k = 0;
  int rows = 0;
  std::vector<int> edge_row, edge_col;
  std::vector<int> row_ptr, row_edges;
  std::vector<int> col_ptr, col_edges;

  void build(int n_, int k_, const std::vector<int>& pairs) {
    n = n_;
    k = k_;
    rows = n - k;
    const int e = static_cast<int>(pairs.size() / 2);
    edge_row.resize(e);
    edge_col.resize(e);
    for (int i = 0; i < e; ++i) {
      edge_row[i] = pairs[2 * i];
      edge_col[i] = pairs[2 * i + 1];
    }
    row_ptr.assign(rows + 1, 0);
    for (int i = 0; i < e; ++i) row_ptr[edge_row[i] + 1]++;
    for (int r = 0; r < rows; ++r) row_ptr[r + 1] += row_ptr[r];
    row_edges.resize(e);
    {
      std::vector<int> fill(row_ptr.begin(), row_ptr.end() - 1);
      for (int i = 0; i < e; ++i) row_edges[fill[edge_row[i]]++] = i;
    }
    col_ptr.assign(n + 1, 0);
    for (int i = 0; i < e; ++i) col_ptr[edge_col[i] + 1]++;
    for (int c = 0; c < n; ++c) col_ptr[c + 1] += col_ptr[c];
    col_edges.resize(e);
    {
      std::vector<int> fill(col_ptr.begin(), col_ptr.end() - 1);
      for (int i = 0; i < e; ++i) col_edges[fill[edge_col[i]]++] = i;
    }
  }

  // H = [A | D] with D the staircase that makes it invertible; so parity is a
  // suffix XOR of the information syndromes, exactly as in Python.
  std::vector<uint8_t> encode(const std::vector<uint8_t>& info) const {
    std::vector<uint8_t> s(rows, 0);
    for (int c = 0; c < k; ++c) {
      if (!info[c]) continue;
      for (int p = col_ptr[c]; p < col_ptr[c + 1]; ++p) {
        const int e = col_edges[p];
        s[edge_row[e]] ^= 1;
      }
    }
    std::vector<uint8_t> cw(n, 0);
    for (int c = 0; c < k; ++c) cw[c] = info[c];
    uint8_t acc = 0;
    for (int r = rows - 1; r >= 0; --r) {
      acc ^= s[r];
      cw[k + r] = acc;
    }
    return cw;
  }

  bool syndrome_ok(const std::vector<uint8_t>& bits) const {
    for (int r = 0; r < rows; ++r) {
      int par = 0;
      for (int p = row_ptr[r]; p < row_ptr[r + 1]; ++p) par ^= bits[edge_col[row_edges[p]]];
      if (par) return false;
    }
    return true;
  }

  using BitCheck = std::function<bool(const std::vector<uint8_t>&)>;

  struct DecodeOpts {
    // 150, measured on the Python receiver (same algorithm, same early exit):
    // raising the cap from 40 cut block FER at every point measured on both
    // profiles and regressed nothing.  The cap only binds on frames that were
    // going to fail anyway; a converged codeword exits early.
    int max_iter = 150;
    bool min_sum = false;
    double ms_scale = 0.75;
    int osd_flips = 0;
    int osd_window = 10;
  };

  // Log-domain sum-product (tanh rule) or normalised min-sum, with a syndrome
  // early exit.  If OSD is enabled and belief propagation gives up, order-2
  // reprocessing re-encodes from the k most reliable columns and flips up to
  // `osd_flips` of the least reliable information bits; a candidate is only
  // accepted when its syndrome is clean and the caller's CRC passes.
  bool decode(const std::vector<double>& llr_in, int max_iter, std::vector<uint8_t>& bits,
              int& iters_used) const {
    DecodeOpts opts;
    opts.max_iter = max_iter;
    return decode(llr_in, opts, bits, iters_used, BitCheck());
  }

  bool decode(const std::vector<double>& llr_in, const DecodeOpts& opts,
              std::vector<uint8_t>& bits, int& iters_used,
              const BitCheck& check = BitCheck()) const {
    const int e = static_cast<int>(llr_in.size());
    if (e < n) {
      bits.assign(n, 0);
      iters_used = 0;
      return false;
    }
    const int ne = static_cast<int>(edge_row.size());
    std::vector<double> msg(ne, 0.0);
    std::vector<double> post(llr_in.begin(), llr_in.begin() + n);
    std::vector<double> v2c(ne);
    std::vector<double> logabs(ne);
    bits.assign(n, 0);
    const int max_iter = std::max(1, opts.max_iter);
    for (int it = 1; it <= max_iter; ++it) {
      for (int i = 0; i < ne; ++i) v2c[i] = post[edge_col[i]] - msg[i];
      for (int r = 0; r < rows; ++r) {
        const int b = row_ptr[r];
        const int en = row_ptr[r + 1];
        if (opts.min_sum) {
          // Normalised min-sum: two smallest magnitudes and the sign product
          // approximate the tanh check-node update in a few operations.
          double min1 = 1e300, min2 = 1e300;
          int arg = -1;
          int negs = 0;
          for (int p = b; p < en; ++p) {
            const int i = row_edges[p];
            const double v = clampd(v2c[i], -60.0, 60.0);
            if (v < 0.0) ++negs;
            const double a = std::fabs(v);
            if (a < min1) {
              min2 = min1;
              min1 = a;
              arg = i;
            } else if (a < min2) {
              min2 = a;
            }
          }
          if (min2 > 1e299) min2 = min1;
          for (int p = b; p < en; ++p) {
            const int i = row_edges[p];
            const int neg = (v2c[i] < 0.0) ? 1 : 0;
            const double sign = ((negs - neg) & 1) ? -1.0 : 1.0;
            msg[i] = opts.ms_scale * sign * (i == arg ? min2 : min1);
          }
          continue;
        }
        double sum = 0.0;
        int negs = 0;
        for (int p = b; p < en; ++p) {
          const int i = row_edges[p];
          const double v = clampd(v2c[i], -60.0, 60.0);
          double t = std::tanh(v * 0.5);
          if (std::fabs(t) < 1e-12) t = (t < 0 ? -1e-12 : 1e-12);
          const double la = std::log(std::min(1.0, std::fabs(t)));
          logabs[i] = la;
          sum += la;
          if (v < 0) ++negs;
        }
        for (int p = b; p < en; ++p) {
          const int i = row_edges[p];
          double excl = sum - logabs[i];
          const int neg = (v2c[i] < 0) ? 1 : 0;
          const double sign = ((negs - neg) & 1) ? -1.0 : 1.0;
          const double mag = std::exp(std::min(excl, 0.0));
          msg[i] = sign * 2.0 * std::atanh(std::min(mag, 1.0 - 1e-12));
        }
      }
      post.assign(llr_in.begin(), llr_in.begin() + n);
      for (int i = 0; i < ne; ++i) post[edge_col[i]] += msg[i];
      for (int c = 0; c < n; ++c) bits[c] = post[c] < 0.0 ? 1 : 0;
      iters_used = it;
      if (syndrome_ok(bits)) {
        if (!check || check(bits)) return true;
        // A clean syndrome with a bad CRC is a miscorrection; OSD may still
        // recover the right word, so stop iterating and fall through to it.
        break;
      }
    }
    if (opts.osd_flips > 0) {
      std::vector<uint8_t> cw;
      if (osd(llr_in, opts.osd_window, opts.osd_flips, cw, check)) {
        bits = cw;
        return true;
      }
    }
    return false;
  }

  // Order-2 ordered-statistics decoding.  H is [A | B]; with the columns
  // ordered by reliability, B is inverted over GF(2) once and a candidate
  // codeword is built as [u, B^-1 A u].  Flipping a few of the least reliable
  // information bits and re-encoding is the order-2 search.
  bool osd(const std::vector<double>& llr, int window, int max_flips,
           std::vector<uint8_t>& out, const BitCheck& check) const {
    if (max_flips <= 0 || rows <= 0 || n <= k) return false;
    // Measured on the Python side (same staircase construction): the least-
    // reliable columns below are always GF(2)-singular for this code family
    // (rank deficiency 3-19 on every real failed block), so the elimination
    // returns false and OSD never fires; a working systematic fallback still
    // recovered 0-2 blocks per 71-110 waterfall failures (BP failures are
    // median 16 info-bit errors deep).  Leave osd_flips at 0 unless the code
    // construction or the failure regime changes.
    const int W = (std::max(rows, n) + 63) / 64;  // 64-bit words per GF(2) row;
    // H carries n columns, B/inv/A carry rows -- the wider of the two packs
    // every matrix (H was packed by rows alone: at (696,168) that is 9 words
    // for 696 columns, and the elimination wrote off the end -- heap corruption
    // the moment osd_flips was raised above its default 0).
    std::vector<uint64_t> H(static_cast<size_t>(rows) * W, 0);
    for (int r = 0; r < rows; ++r) {
      for (int p = row_ptr[r]; p < row_ptr[r + 1]; ++p) {
        const int c = edge_col[row_edges[p]];
        H[static_cast<size_t>(r) * W + (c >> 6)] |= 1ULL << (c & 63);
      }
    }

    std::vector<int> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
      return std::fabs(llr[a]) > std::fabs(llr[b]);
    });

    // B^-1, with B the rows x rows block of the least reliable columns.
    std::vector<uint64_t> B(static_cast<size_t>(rows) * W, 0);
    std::vector<uint64_t> inv(static_cast<size_t>(rows) * W, 0);
    for (int r = 0; r < rows; ++r) {
      inv[static_cast<size_t>(r) * W + (r >> 6)] = 1ULL << (r & 63);
      for (int c = k; c < n; ++c) {
        const int col = order[c];
        if ((H[static_cast<size_t>(r) * W + (col >> 6)] >> (col & 63)) & 1ULL) {
          B[static_cast<size_t>(r) * W + ((c - k) >> 6)] |= 1ULL << ((c - k) & 63);
        }
      }
    }
    for (int col = 0; col < rows; ++col) {
      int piv = -1;
      for (int r = col; r < rows; ++r) {
        if ((B[static_cast<size_t>(r) * W + (col >> 6)] >> (col & 63)) & 1ULL) {
          piv = r;
          break;
        }
      }
      if (piv < 0) return false;
      if (piv != col) {
        for (int w = 0; w < W; ++w) {
          std::swap(B[static_cast<size_t>(col) * W + w], B[static_cast<size_t>(piv) * W + w]);
          std::swap(inv[static_cast<size_t>(col) * W + w], inv[static_cast<size_t>(piv) * W + w]);
        }
      }
      for (int r = 0; r < rows; ++r) {
        if (r == col) continue;
        if ((B[static_cast<size_t>(r) * W + (col >> 6)] >> (col & 63)) & 1ULL) {
          for (int w = 0; w < W; ++w) {
            B[static_cast<size_t>(r) * W + w] ^= B[static_cast<size_t>(col) * W + w];
            inv[static_cast<size_t>(r) * W + w] ^= inv[static_cast<size_t>(col) * W + w];
          }
        }
      }
    }

    // A as packed columns, so a candidate's syndrome is a few row XORs.
    std::vector<uint64_t> A(static_cast<size_t>(k) * W, 0);
    for (int c = 0; c < k; ++c) {
      const int col = order[c];
      for (int r = 0; r < rows; ++r) {
        if ((H[static_cast<size_t>(r) * W + (col >> 6)] >> (col & 63)) & 1ULL) {
          A[static_cast<size_t>(c) * W + (r >> 6)] |= 1ULL << (r & 63);
        }
      }
    }

    std::vector<uint8_t> base(k);
    for (int c = 0; c < k; ++c) base[c] = llr[order[c]] < 0.0 ? 1 : 0;
    std::vector<uint64_t> s(W), p(W);
    auto build = [&](const std::vector<uint8_t>& u, std::vector<uint8_t>& cw) {
      std::fill(s.begin(), s.end(), 0);
      for (int c = 0; c < k; ++c) {
        if (!u[c]) continue;
        for (int w = 0; w < W; ++w) s[w] ^= A[static_cast<size_t>(c) * W + w];
      }
      std::fill(p.begin(), p.end(), 0);
      for (int r = 0; r < rows; ++r) {
        if ((s[r >> 6] >> (r & 63)) & 1ULL) {
          for (int w = 0; w < W; ++w) p[w] ^= inv[static_cast<size_t>(r) * W + w];
        }
      }
      cw.assign(n, 0);
      for (int c = 0; c < k; ++c) cw[order[c]] = u[c];
      for (int r = 0; r < rows; ++r) cw[order[k + r]] = (p[r >> 6] >> (r & 63)) & 1ULL;
    };
    auto accept = [&](const std::vector<uint8_t>& cw) {
      return syndrome_ok(cw) && (!check || check(cw));
    };

    std::vector<uint8_t> u = base;
    std::vector<uint8_t> cw;
    build(u, cw);
    if (accept(cw)) {
      out = cw;
      return true;
    }
    const int lo = std::max(0, k - std::max(1, window));
    for (int a = lo; a < k; ++a) {
      u = base;
      u[a] ^= 1;
      build(u, cw);
      if (accept(cw)) {
        out = cw;
        return true;
      }
      if (max_flips >= 2) {
        for (int b = a + 1; b < k; ++b) {
          u[b] ^= 1;
          build(u, cw);
          if (accept(cw)) {
            out = cw;
            return true;
          }
          u[b] ^= 1;
        }
      }
    }
    return false;
  }
};

// ---------------------------------------------------------------------- QAM

struct Qam {
  int bps = 2;
  int half = 1;
  int nlev = 2;
  std::vector<double> lv;

  explicit Qam(int bits_per_symbol) : bps(bits_per_symbol) {
    if (bps == 1) {
      lv = {1.0, -1.0};
      half = 0;
      nlev = 2;
      return;
    }
    half = bps / 2;
    nlev = 1 << half;
    const double scale = std::sqrt(2.0 * (static_cast<double>(nlev) * nlev - 1.0) / 3.0);
    lv.resize(nlev);
    for (int i = 0; i < nlev; ++i) {
      const int g = i ^ (i >> 1);
      lv[i] = (2.0 * g - (nlev - 1)) / scale;
    }
  }

  cpx map(const uint8_t* bits) const {
    if (bps == 1) return bits[0] == 0 ? cpx(1.0, 0.0) : cpx(-1.0, 0.0);
    int ii = 0, qi = 0;
    for (int j = 0; j < half; ++j) ii = (ii << 1) | bits[j];
    for (int j = 0; j < half; ++j) qi = (qi << 1) | bits[half + j];
    return cpx(lv[ii], lv[qi]);
  }

  void demap(const cpx& s, double var, double* out) const {
    const double v = std::max(var, 1e-9);
    if (bps == 1) {
      out[0] = 4.0 * s.real() / v;
      return;
    }
    for (int j = 0; j < half; ++j) {
      double d0i = 1e300, d1i = 1e300, d0q = 1e300, d1q = 1e300;
      for (int i = 0; i < nlev; ++i) {
        const double dr = s.real() - lv[i];
        const double di = s.imag() - lv[i];
        const double a = dr * dr;
        const double b = di * di;
        if ((i >> (half - 1 - j)) & 1) {
          d1i = std::min(d1i, a);
          d1q = std::min(d1q, b);
        } else {
          d0i = std::min(d0i, a);
          d0q = std::min(d0q, b);
        }
      }
      out[j] = (d1i - d0i) / v;
      out[half + j] = (d1q - d0q) / v;
    }
  }
};

// ------------------------------------------------------------------- helpers

double interp_at(const std::vector<int>& xs, const std::vector<double>& ys, int x) {
  if (x <= xs.front()) return ys.front();
  if (x >= xs.back()) return ys.back();
  size_t i = 1;
  while (i < xs.size() && xs[i] < x) ++i;
  const double x0 = xs[i - 1], x1 = xs[i];
  const double t = (x - x0) / (x1 - x0);
  return ys[i - 1] + t * (ys[i] - ys[i - 1]);
}

struct RungMeta {
  std::string name;
  int index = 0;
  int bps = 0;
  int rep = 1;
  int block_mult = 1;
  bool uncoded = false;
  int n = 0;
  int k = 0;
  int edges = 0;
  size_t edge_off = 0;
  size_t perm_off[13] = {0};
};

}  // namespace

// ----------------------------------------------------------------------- Impl

struct Modem::Impl {
  std::vector<char> blob;
  std::vector<cpx> preamble;
  std::vector<cpx> pilot_syms;
  std::vector<int> pilot_bins;
  std::vector<int> data_bins;
  Code header;
  std::vector<Code> codes;      // one per rung (may be shared)
  std::vector<bool> has_code;
  std::vector<RungMeta> rungs;
  std::vector<std::vector<int>> perms;  // [rung][blocks-1]
  bool cir_equalize = false;            // DecodeConfig sync (E11b item 1)

  const float* f32(size_t off) const {
    return reinterpret_cast<const float*>(blob.data() + off);
  }
  const int32_t* i32(size_t off) const {
    return reinterpret_cast<const int32_t*>(blob.data() + off);
  }

  void load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path +
                                      " (pass --data, set HALCYON_DATA, or run tools/dump_cpp_data.py)");
    blob.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (blob.size() < 1024) throw std::runtime_error("table file is truncated: " + path);

    preamble.resize(kPreambleSamples);
    for (int i = 0; i < kPreambleSamples; ++i) {
      preamble[i] = cpx(f32(kPreambleOff)[2 * i], f32(kPreambleOff)[2 * i + 1]);
    }
    pilot_syms.resize(kPilots);
    for (int i = 0; i < kPilots; ++i) {
      pilot_syms[i] = cpx(f32(kPilotOff)[2 * i], f32(kPilotOff)[2 * i + 1]);
    }
    for (int b = kBinLo; b <= kBinHi; ++b) {
      if ((b - kBinLo) % kPilotStep == 0) {
        pilot_bins.push_back(b);
      } else {
        data_bins.push_back(b);
      }
    }
    if (static_cast<int>(pilot_bins.size()) != kPilots ||
        static_cast<int>(data_bins.size()) != kDataCarriers) {
      throw std::runtime_error("table geometry does not match the header constants");
    }

    std::vector<int> hpairs(kHeaderEdges * 2);
    for (int i = 0; i < kHeaderEdges * 2; ++i) hpairs[i] = i32(kHeaderEdgeOff)[i];
    header.build(kHeaderN, kHeaderK, hpairs);

    rungs.resize(kRungCount);
    codes.resize(kRungCount);
    has_code.assign(kRungCount, false);
    perms.resize(kRungCount);
    for (int r = 0; r < kRungCount; ++r) {
      const Rung& src = kRungTable[r];
      RungMeta m;
      m.name = src.name;
      m.index = src.index;
      m.bps = src.bps;
      m.rep = src.rep;
      m.block_mult = src.block_mult;
      m.uncoded = src.uncoded != 0;
      m.n = src.n;
      m.k = src.k;
      m.edges = src.edges;
      m.edge_off = src.edge_off;
      for (int b = 0; b < 13; ++b) m.perm_off[b] = src.perm_off[b];
      rungs[r] = m;
      if (!m.uncoded) {
        std::vector<int> pairs(m.edges * 2);
        for (int i = 0; i < m.edges * 2; ++i) pairs[i] = i32(m.edge_off)[i];
        // block_code() uses the code of length n/rep: the repetition is in the
        // airtime, not in the codeword.
        codes[r].build(m.n / std::max(1, m.rep), m.k, pairs);
        has_code[r] = true;
      }

    }
  }

  std::vector<int> perm_for(int rung, int blocks) const {
    const RungMeta& m = rungs[rung];
    const size_t len = static_cast<size_t>(blocks) * m.n;
    std::vector<int> out(len);
    const int32_t* p = i32(m.perm_off[blocks]);
    for (size_t i = 0; i < len; ++i) out[i] = p[i];
    // A table that is not a permutation of [0, len) would write outside the
    // LLR buffer rather than fail; check it here so a bad dump is loud.
    int pmax = -1;
    for (int v : out) pmax = std::max(pmax, v);
    if (pmax < 0 || static_cast<size_t>(pmax) >= len) {
      throw std::runtime_error("interleaver table inconsistent for rung " +
                               std::to_string(rung) + " with " + std::to_string(blocks) +
                               " blocks (max index " + std::to_string(pmax) + ", length " +
                               std::to_string(len) + ")");
    }
    return out;
  }

  std::vector<cpx> modulate(const std::vector<cpx>& data, int n_syms) const {
    std::vector<cpx> out(static_cast<size_t>(n_syms) * kSymLen);
    std::vector<cpx> grid(kFft);
    for (int s = 0; s < n_syms; ++s) {
      std::fill(grid.begin(), grid.end(), cpx(0.0, 0.0));
      for (int p = 0; p < kPilots; ++p) grid[pilot_bins[p]] = pilot_syms[p];
      for (int d = 0; d < kDataCarriers; ++d) {
        grid[data_bins[d]] = data[static_cast<size_t>(s) * kDataCarriers + d];
      }
      fft(grid, true);
      // numpy's ifft is scaled by 1/N and Phy._symbol multiplies by sqrt(N), so
      // the net factor is 1/sqrt(N).  Get it wrong and the waveform is still
      // decodable (the receiver normalises by its channel estimate) but it is
      // not the same signal, which would break sample-level interop.
      const double scale = 1.0 / std::sqrt(static_cast<double>(kFft));
      // cyclic prefix: last cp samples, then the symbol
      for (int i = 0; i < kCp; ++i) {
        out[static_cast<size_t>(s) * kSymLen + i] = grid[kFft - kCp + i] * scale;
      }
      for (int i = 0; i < kFft; ++i) {
        out[static_cast<size_t>(s) * kSymLen + kCp + i] = grid[i] * scale;
      }
    }
    return out;
  }

  struct Demod {
    std::vector<cpx> X;
    std::vector<double> var_c;   // per-cell noise variance after equalisation
    std::vector<double> hmag2;   // |H|^2 per cell, for the LLR weighting
    double var = 1.0;
    double snr_db = -99.0;
  };

  // ---------------------------------------------------------------------
  // Adaptive time-model CIR equaliser (E11b item 1).  Exact mirror of
  // halcyon/ofdm.py Phy.cir_equalize: per sub-window, fit a delay-domain
  // channel (13 taps at 1/(2B) spacing, 0..2.19 ms) whose complex tap gains
  // follow a line over the sub-window, h_k(t) = a_k + b_k*beta -- the linear
  // term tracks the 2-path interference pattern's rotation, which a static
  // fit smears.  The sub-window size is selected by held-out pilot
  // prediction error (every 4th pilot from index 3 is held out); W=8 wins
  // only when its held-out error is strictly lower -- ties go to the smaller,
  // drift-robust window.  Gated behind DecodeConfig::cir_equalize (default
  // OFF); see results/e11b_dispersion_campaign.md.

  // Complex Gaussian elimination with partial pivoting; result in b (by
  // reference -- passing b by value silently returned the original rhs as
  // the "solution" and only showed up on fading, where the wrong per-tap
  // coefficients wreck the LLRs).
  static bool cir_solve(std::vector<cpx> A, std::vector<cpx>& b) {
    const int n = static_cast<int>(b.size());
    for (int col = 0; col < n; ++col) {
      int piv = col;
      double best = std::abs(A[static_cast<size_t>(col) * n + col]);
      for (int r = col + 1; r < n; ++r) {
        const double v = std::abs(A[static_cast<size_t>(r) * n + col]);
        if (v > best) {
          best = v;
          piv = r;
        }
      }
      if (best < 1e-14) return false;
      if (piv != col) {
        for (int k = 0; k < n; ++k)
          std::swap(A[static_cast<size_t>(col) * n + k],
                    A[static_cast<size_t>(piv) * n + k]);
        std::swap(b[col], b[piv]);
      }
      const cpx diag = A[static_cast<size_t>(col) * n + col];
      for (int r = col + 1; r < n; ++r) {
        const cpx f = A[static_cast<size_t>(r) * n + col] / diag;
        if (f == cpx(0.0, 0.0)) continue;
        for (int k = col; k < n; ++k)
          A[static_cast<size_t>(r) * n + k] -=
              f * A[static_cast<size_t>(col) * n + k];
        b[r] -= f * b[col];
      }
    }
    for (int r = n - 1; r >= 0; --r) {
      cpx acc = b[r];
      for (int k = r + 1; k < n; ++k)
        acc -= A[static_cast<size_t>(r) * n + k] * b[k];
      b[r] = acc / A[static_cast<size_t>(r) * n + r];
    }
    return true;
  }

  Demod cir_demodulate(const std::vector<cpx>& rx, int n_syms) const {
    constexpr double kPi = 3.14159265358979323846;
    const int S = n_syms, P = kPilots, D = kDataCarriers, K = 13;
    Demod d;
    d.X.assign(static_cast<size_t>(S) * D, cpx(0.0, 0.0));
    d.hmag2.assign(static_cast<size_t>(S) * D, 0.0);
    std::vector<cpx> Y(static_cast<size_t>(S) * kFft, cpx(0.0, 0.0));
    std::vector<cpx> buf(kFft);
    for (int s = 0; s < S; ++s) {
      const size_t base = static_cast<size_t>(s) * kSymLen + kCp;
      if (base + kFft > rx.size()) break;
      for (int i = 0; i < kFft; ++i) buf[i] = rx[base + i];
      fft(buf, false);
      for (int i = 0; i < kFft; ++i)
        Y[static_cast<size_t>(s) * kFft + i] = buf[i];
    }
    std::vector<cpx> Hp(static_cast<size_t>(S) * P);
    for (int s = 0; s < S; ++s)
      for (int p = 0; p < P; ++p)
        Hp[static_cast<size_t>(s) * P + p] =
            Y[static_cast<size_t>(s) * kFft + pilot_bins[p]] / pilot_syms[p];

    // Python: bandwidth_hz = active.size * fs / n_fft with active the
    // kPilots + kDataCarriers occupied bins.
    const double bw = static_cast<double>(P + D) * kFs / kFft;
    const double fp = static_cast<double>(kFs) / kFft;
    std::vector<cpx> Vp(static_cast<size_t>(P) * K),
        Vd(static_cast<size_t>(D) * K);
    for (int p = 0; p < P; ++p)
      for (int k = 0; k < K; ++k)
        Vp[static_cast<size_t>(p) * K + k] = std::exp(cpx(
            0.0, -2.0 * kPi * pilot_bins[p] * fp * k / (2.0 * bw)));
    for (int dd = 0; dd < D; ++dd)
      for (int k = 0; k < K; ++k)
        Vd[static_cast<size_t>(dd) * K + k] = std::exp(cpx(
            0.0, -2.0 * kPi * data_bins[dd] * fp * k / (2.0 * bw)));

    auto betas = [](int nw, std::vector<double>& out) {
      out.resize(nw);
      const double c = (nw - 1) / 2.0;
      const double den = std::max(c, 1e-9);
      for (int j = 0; j < nw; ++j) out[j] = (j - c) / den;
    };

    // Least squares for [a;b] with per-tap line model, on the pilot subset
    // `cols`.  The normal equations carry the nw factor: the rhs sums over
    // symbols while V^H V is the per-symbol Gram (a missing nw scaled the
    // fit ~nw x -- measured: reported snr -40 dB, every point 0/20).  The
    // ridge uses the TOTAL pilot count like the Python (CIR_RIDGE*P*nw).
    auto cir_fit = [&](const std::vector<cpx>& Hw, int nw,
                       const std::vector<int>& cols) {
      const int Pc = static_cast<int>(cols.size());
      const double lam = 1e-2 * P * nw;
      std::vector<cpx> S0(static_cast<size_t>(K) * K, cpx(0.0, 0.0));
      for (int k1 = 0; k1 < K; ++k1)
        for (int k2 = 0; k2 < K; ++k2) {
          cpx acc(0.0, 0.0);
          for (int q = 0; q < Pc; ++q)
            acc += std::conj(Vp[static_cast<size_t>(cols[q]) * K + k1]) *
                   Vp[static_cast<size_t>(cols[q]) * K + k2];
          S0[static_cast<size_t>(k1) * K + k2] = acc;
        }
      std::vector<double> beta;
      betas(nw, beta);
      double m1 = 0.0, m2 = 0.0;
      for (double v : beta) {
        m1 += v;
        m2 += v * v;
      }
      const int n = 2 * K;
      std::vector<cpx> A(static_cast<size_t>(n) * n, cpx(0.0, 0.0));
      std::vector<cpx> rhs(n, cpx(0.0, 0.0));
      for (int i = 0; i < K; ++i)
        for (int j = 0; j < K; ++j) {
          const cpx s0 = static_cast<double>(nw) * S0[static_cast<size_t>(i) * K + j];
          A[static_cast<size_t>(i) * n + j] += s0;
          A[static_cast<size_t>(i) * n + K + j] += m1 * s0;
          A[static_cast<size_t>(K + i) * n + j] += m1 * s0;
          A[static_cast<size_t>(K + i) * n + K + j] += m2 * s0;
        }
      for (int i = 0; i < n; ++i)
        A[static_cast<size_t>(i) * n + i] += lam;
      for (int s = 0; s < nw; ++s)
        for (int k = 0; k < K; ++k) {
          cpx r(0.0, 0.0);
          for (int q = 0; q < Pc; ++q)
            r += std::conj(Vp[static_cast<size_t>(cols[q]) * K + k]) *
                 Hw[static_cast<size_t>(s) * Pc + q];
          rhs[k] += r;
          rhs[K + k] += beta[s] * r;
        }
      std::vector<cpx> a(K), b(K);
      if (cir_solve(A, rhs)) {
        for (int k = 0; k < K; ++k) {
          a[k] = rhs[k];
          b[k] = rhs[K + k];
        }
      }

      // Unreachable with the ridge (basis columns are unit modulus, so the
      // Gram is diagonally dominated): a zero fit degrades gracefully to a
      // floored-division null rather than propagating garbage.
      return std::make_pair(a, b);
    };

    std::vector<int> val_p, tr_p, all_p(P);
    for (int p = 0; p < P; ++p) {
      all_p[p] = p;
      if (p >= 3 && (p - 3) % 4 == 0) val_p.push_back(p);
      else tr_p.push_back(p);
    }
    auto heldout = [&](int w) {
      double tot = 0.0;
      int cnt = 0;
      for (int s0 = 0; s0 < S; s0 += w) {
        const int nw = std::min(w, S - s0);
        if (nw < 2) continue;
        std::vector<cpx> Hw(static_cast<size_t>(nw) * tr_p.size());
        for (int j = 0; j < nw; ++j)
          for (size_t q = 0; q < tr_p.size(); ++q)
            Hw[static_cast<size_t>(j) * tr_p.size() + q] =
                Hp[static_cast<size_t>(s0 + j) * P + tr_p[q]];
        const auto ab = cir_fit(Hw, nw, tr_p);
        std::vector<double> beta;
        betas(nw, beta);
        double err = 0.0;
        for (int j = 0; j < nw; ++j)
          for (int p : val_p) {
            cpx pred(0.0, 0.0);
            for (int k = 0; k < K; ++k)
              pred += (ab.first[k] + beta[j] * ab.second[k]) *
                      Vp[static_cast<size_t>(p) * K + k];
            err += std::norm(Hp[static_cast<size_t>(s0 + j) * P + p] - pred);
          }
        tot += err / (nw * static_cast<double>(val_p.size()));
        ++cnt;
      }
      return cnt > 0 ? tot / cnt : 0.0;
    };
    int wsel = 2;
    double var_hold = -1.0;
    if (S >= 4) {
      const double e2 = heldout(2), e8 = heldout(8);
      if (e8 < e2) {
        wsel = 8;
        var_hold = e8;
      } else {
        var_hold = e2;
      }
    }

    std::vector<cpx> Hd(static_cast<size_t>(S) * D);
    std::vector<double> resid(static_cast<size_t>(S) * P, 0.0);
    for (int s0 = 0; s0 < S; s0 += wsel) {
      const int nw = std::min(wsel, S - s0);
      std::vector<cpx> Hw(static_cast<size_t>(nw) * P);
      for (int j = 0; j < nw; ++j)
        for (int p = 0; p < P; ++p)
          Hw[static_cast<size_t>(j) * P + p] = Hp[static_cast<size_t>(s0 + j) * P + p];
      const auto ab = cir_fit(Hw, nw, all_p);
      std::vector<double> beta;
      betas(nw, beta);
      for (int j = 0; j < nw; ++j) {
        for (int dd = 0; dd < D; ++dd) {
          cpx hj(0.0, 0.0);
          for (int k = 0; k < K; ++k)
            hj += (ab.first[k] + beta[j] * ab.second[k]) *
                  Vd[static_cast<size_t>(dd) * K + k];
          Hd[static_cast<size_t>(s0 + j) * D + dd] = hj;
        }
        for (int p = 0; p < P; ++p) {
          cpx model(0.0, 0.0);
          for (int k = 0; k < K; ++k)
            model += (ab.first[k] + beta[j] * ab.second[k]) *
                     Vp[static_cast<size_t>(p) * K + k];
          resid[static_cast<size_t>(s0 + j) * P + p] =
              std::norm(Hp[static_cast<size_t>(s0 + j) * P + p] - model);
        }
      }
    }

    // Variance source (mirrors the Python, advisor probe adopted): the
    // HELD-OUT prediction MSE at the selected window -- the error an unseen
    // pilot cell sees, estimation noise included, no dof fudge.  The pooled
    // training residual understates the data-cell error while the fit drifts
    // (it was the moderate@+10 -2; held-out variance closes it to base).
    // Tiny windows (S < 4) have no held-out estimate: training residual with
    // the pooled 2K dof correction (S*P residuals, 2K fitted parameters).
    double rsum = 0.0;
    for (double v : resid) rsum += v;
    const double sp = static_cast<double>(S) * P;
    const double var_h = var_hold >= 0.0
                             ? var_hold
                             : (sp > 0 ? rsum / sp : 0.0) *
                                   sp / std::max(sp - 2.0 * K, 1.0);
    double hpow = 0.0;
    for (const cpx& h : Hp) hpow += std::norm(h);
    hpow = sp > 0 ? hpow / sp : 1.0;
    if (hpow <= 0.0) hpow = 1.0;
    const double var = std::max(var_h / hpow, 1e-12);
    double hp2 = 0.0;
    for (const cpx& h : Hd) hp2 += std::norm(h);
    hp2 /= std::max<size_t>(1, static_cast<size_t>(S) * D);
    if (hp2 <= 0.0) hp2 = 1.0;
    d.var_c.assign(static_cast<size_t>(S) * D, 0.0);
    for (int s = 0; s < S; ++s)
      for (int dd = 0; dd < D; ++dd) {
        const size_t at = static_cast<size_t>(s) * D + dd;
        const cpx h = Hd[at];
        const cpx denom = std::abs(h) < 1e-12 ? cpx(1e-12, 0.0) : h;
        d.X[at] = Y[static_cast<size_t>(s) * kFft + data_bins[dd]] / denom;
        const double h2 = std::norm(h);
        d.hmag2[at] = h2;
        d.var_c[at] = var * hp2 / std::max(h2, hp2 * 1e-3);
      }
    double post = 0.0;
    for (const cpx& x : d.X) post += std::norm(x);
    post /= std::max<size_t>(1, d.X.size());
    d.snr_db = 10.0 * std::log10(std::max(post / var - 1.0, 1e-4));
    d.var = var;
    return d;
  }

  Demod demodulate(const std::vector<cpx>& rx, int n_syms) const {
    if (cir_equalize) return cir_demodulate(rx, n_syms);
    Demod d;
    d.X.assign(static_cast<size_t>(n_syms) * kDataCarriers, cpx(0.0, 0.0));
    d.hmag2.assign(static_cast<size_t>(n_syms) * kDataCarriers, 0.0);
    std::vector<cpx> Y(static_cast<size_t>(n_syms) * kFft, cpx(0.0, 0.0));
    std::vector<cpx> buf(kFft);
    for (int s = 0; s < n_syms; ++s) {
      const size_t base = static_cast<size_t>(s) * kSymLen + kCp;
      if (base + kFft > rx.size()) break;
      for (int i = 0; i < kFft; ++i) buf[i] = rx[base + i];
      fft(buf, false);
      for (int i = 0; i < kFft; ++i) Y[static_cast<size_t>(s) * kFft + i] = buf[i];
    }

    // H from the pilots, smoothed across pilots then (if there are enough
    // symbols) across time, exactly as the Python receiver does.
    std::vector<cpx> Hp(static_cast<size_t>(n_syms) * kPilots);
    for (int s = 0; s < n_syms; ++s) {
      for (int p = 0; p < kPilots; ++p) {
        Hp[static_cast<size_t>(s) * kPilots + p] =
            Y[static_cast<size_t>(s) * kFft + pilot_bins[p]] / pilot_syms[p];
      }
    }
    std::vector<cpx> Hs = Hp;
    for (int s = 0; s < n_syms; ++s) {
      for (int p = 0; p < kPilots; ++p) {
        const cpx a = Hp[static_cast<size_t>(s) * kPilots + std::max(0, p - 1)];
        const cpx b = Hp[static_cast<size_t>(s) * kPilots + p];
        const cpx c = Hp[static_cast<size_t>(s) * kPilots + std::min(kPilots - 1, p + 1)];
        Hs[static_cast<size_t>(s) * kPilots + p] = 0.25 * a + 0.5 * b + 0.25 * c;
      }
    }
    if (n_syms >= 5) {
      // Time axis: 5-tap binomial [1,4,6,4,1]/16.  Five symbols (~240 ms) sit
      // well inside the ~1 s fading coherence time, so widening this axis only
      // averages noise and never smears real fading; it halves the AWGN error
      // rate near threshold and is neutral on dispersive paths.  The frequency
      // axis above stays 3-tap on purpose -- widening *that* one averages across
      // frequency-selective fades and doubles the error rate on a 'poor' path.
      // Mirrors halcyon/ofdm.py _smooth_pilots exactly (edge-clamped, same taps).
      const double k5[5] = {1.0 / 16.0, 4.0 / 16.0, 6.0 / 16.0, 4.0 / 16.0, 1.0 / 16.0};
      std::vector<cpx> T = Hs;
      for (int s = 0; s < n_syms; ++s) {
        for (int p = 0; p < kPilots; ++p) {
          cpx acc(0.0, 0.0);
          for (int j = 0; j < 5; ++j) {
            const int sj = std::max(0, std::min(n_syms - 1, s + j - 2));
            acc += k5[j] * T[static_cast<size_t>(sj) * kPilots + p];
          }
          Hs[static_cast<size_t>(s) * kPilots + p] = acc;
        }
      }
    } else if (n_syms >= 3) {
      // Short segment (repeated header): three taps, as before.
      std::vector<cpx> T = Hs;
      for (int s = 0; s < n_syms; ++s) {
        const int s0 = std::max(0, s - 1), s2 = std::min(n_syms - 1, s + 1);
        for (int p = 0; p < kPilots; ++p) {
          Hs[static_cast<size_t>(s) * kPilots + p] =
              0.25 * T[static_cast<size_t>(s0) * kPilots + p] +
              0.5 * T[static_cast<size_t>(s) * kPilots + p] +
              0.25 * T[static_cast<size_t>(s2) * kPilots + p];
        }
      }
    }

    for (int s = 0; s < n_syms; ++s) {
      std::vector<double> re(kPilots), im(kPilots);
      for (int p = 0; p < kPilots; ++p) {
        re[p] = Hs[static_cast<size_t>(s) * kPilots + p].real();
        im[p] = Hs[static_cast<size_t>(s) * kPilots + p].imag();
      }
      for (int k = 0; k < kDataCarriers; ++k) {
        const int bin = data_bins[k];
        const cpx h(interp_at(pilot_bins, re, bin), interp_at(pilot_bins, im, bin));
        const double mag = std::abs(h);
        // Floor the estimate rather than only guarding the exact zero: h can
        // be zero when the pilot interpolation extrapolates, and a null
        // channel makes the per-cell variance infinite; both poison a block.
        const double mag2 = std::max(mag * mag, 1e-12);
        const cpx denom = mag < 1e-6 ? cpx(1e-6, 0.0) : h;
        const size_t at = static_cast<size_t>(s) * kDataCarriers + k;
        d.X[at] = Y[static_cast<size_t>(s) * kFft + bin] / denom;
        d.hmag2[at] = mag2;
      }
    }

    // Noise from the 3-point curvature of the pilot estimate (factor 1.5).
    double var_h = 0.0;
    double hpow = 0.0;
    int nres = 0;
    for (int s = 0; s < n_syms; ++s) {
      for (int p = 0; p < kPilots; ++p) {
        hpow += std::norm(Hp[static_cast<size_t>(s) * kPilots + p]);
        if (p >= 1 && p + 1 < kPilots) {
          const cpx res = Hp[static_cast<size_t>(s) * kPilots + p] -
                          0.5 * (Hp[static_cast<size_t>(s) * kPilots + p - 1] +
                                 Hp[static_cast<size_t>(s) * kPilots + p + 1]);
          var_h += std::norm(res);
          ++nres;
        }
      }
    }
    if (nres > 0) var_h /= (1.5 * nres);
    hpow = hpow / std::max(1, n_syms * kPilots);
    d.var = std::max(var_h / (hpow > 0.0 ? hpow : 1.0), 1e-12);
    // After dividing by H, a cell's noise variance is sigma^2/|H|^2.  A faded
    // carrier should not carry the same weight as a strong one, so keep the
    // per-cell variance; the scalar d.var is its average-power reference.
    d.var_c.resize(d.X.size());
    for (size_t i = 0; i < d.X.size(); ++i) {
      const double h2 = std::max(d.hmag2[i], hpow * 1e-3);
      d.var_c[i] = d.var * hpow / std::max(h2, 1e-12);
    }
    double post = 0.0;
    for (const cpx& x : d.X) post += std::norm(x);
    post /= std::max<size_t>(1, d.X.size());
    d.snr_db = 10.0 * std::log10(std::max(post / d.var - 1.0, 1e-4));
    return d;
  }

  // Deep-SNR rescue equaliser: ONE complex gain for the whole window -- the
  // coherent mean of every pilot observation (hundreds on a repeated header)
  // -- after a sub-window straight-line fit removes residual CFO drift, with
  // the LLR scale the pilot-residual variance referred to that gain.
  // Per-cell and per-symbol estimates are noise-dominated below about -10 dB;
  // the flat model is wrong on dispersive paths, which is what demodulate()
  // above is for.  Mirrors halcyon/ofdm.py Phy.demodulate_scalar exactly.
  struct ScalarDemod {
    std::vector<cpx> X;  // n_syms * kDataCarriers, symbol-major
    double var = 1.0;
    double snr_db = -40.0;
  };

  ScalarDemod demodulate_scalar(const std::vector<cpx>& rx, int n_syms) const {
    ScalarDemod d;
    d.X.assign(static_cast<size_t>(n_syms) * kDataCarriers, cpx(0.0, 0.0));
    std::vector<cpx> Y(static_cast<size_t>(n_syms) * kFft, cpx(0.0, 0.0));
    std::vector<cpx> buf(kFft);
    for (int s = 0; s < n_syms; ++s) {
      const size_t base = static_cast<size_t>(s) * kSymLen + kCp;
      if (base + kFft > rx.size()) break;
      for (int i = 0; i < kFft; ++i) buf[i] = rx[base + i];
      fft(buf, false);
      for (int i = 0; i < kFft; ++i) Y[static_cast<size_t>(s) * kFft + i] = buf[i];
    }
    // Residual-CFO tracking (mirrors halcyon/ofdm.py): a per-SYMBOL phase
    // estimate is uniform noise at these depths, so phase is estimated at the
    // SUB-WINDOW level, where pilot averaging still works: <=16 sub-windows
    // of >=8 symbols, one flat gain each, a straight line least-squares fitted
    // to the unwrapped sub-window phases, every symbol derotated by that line
    // before the gain division.  The slope is clamped to the no-wrap bound (one
    // sub-window inside pi radians) and collapses to plain flat gain when the
    // estimate is garbage or the window is too short / not evenly splittable.
    std::vector<cpx> Hp(static_cast<size_t>(n_syms) * kPilots);
    for (int s = 0; s < n_syms; ++s) {
      for (int p = 0; p < kPilots; ++p) {
        Hp[static_cast<size_t>(s) * kPilots + p] =
            Y[static_cast<size_t>(s) * kFft + pilot_bins[p]] / pilot_syms[p];
      }
    }
    const double T = static_cast<double>(kSymLen) / kFs;  // seconds per symbol
    const int W = std::min(16, std::max(1, n_syms / 8));
    double df = 0.0;  // fitted slope, radians per second
    if (W >= 2 && n_syms % W == 0) {
      const int per = n_syms / W;
      std::vector<cpx> Hs(static_cast<size_t>(W));
      std::vector<double> ts(static_cast<size_t>(W)), ph(static_cast<size_t>(W)),
          wt(static_cast<size_t>(W));
      const double inv = 1.0 / (static_cast<double>(per) * kPilots);
      double sum_wt = 0.0, sum_wt_ph = 0.0, tsum = 0.0;
      for (int w = 0; w < W; ++w) {
        cpx acc(0.0, 0.0);
        const size_t base = static_cast<size_t>(w * per) * kPilots;
        for (int i = 0; i < per * kPilots; ++i) acc += Hp[base + i];
        Hs[w] = acc * inv;
        ts[w] = (w + 0.5) * per * T;
        tsum += ts[w];
        wt[w] = std::abs(Hs[w]);
        sum_wt += wt[w];
      }
      // np.unwrap semantics: fold each phase step beyond +-pi, accumulate.
      for (int w = 0; w < W; ++w) {
        double a = std::arg(Hs[w]);
        if (w > 0) {
          double step = a - ph[w - 1];
          while (step > kPi) step -= 2.0 * kPi;
          while (step < -kPi) step += 2.0 * kPi;
          a = ph[w - 1] + step;
        }
        ph[w] = a;
        sum_wt_ph += wt[w] * ph[w];
      }
      const double tbar = tsum / W;
      const double pbar = sum_wt > 0.0 ? sum_wt_ph / sum_wt : 0.0;
      double den = 0.0, num = 0.0;
      for (int w = 0; w < W; ++w) {
        den += wt[w] * (ts[w] - tbar) * (ts[w] - tbar);
        num += wt[w] * (ts[w] - tbar) * (ph[w] - pbar);
      }
      if (den > 0.0) {
        df = num / den;
        const double lim = kPi / (per * T);
        if (std::abs(df) > 2.0 * lim) df = 0.0;
        else df = std::max(-lim, std::min(lim, df));
      }
    }
    // Derotate every symbol by the fitted line, then one flat gain (the
    // intercept is absorbed by the gain's own phase).
    std::vector<cpx> rot(static_cast<size_t>(n_syms));
    for (int s = 0; s < n_syms; ++s) {
      const double ang = -df * s * T;
      rot[static_cast<size_t>(s)] = cpx(std::cos(ang), std::sin(ang));
    }
    std::vector<cpx> Hpc(static_cast<size_t>(n_syms) * kPilots);
    cpx g(0.0, 0.0);
    for (int s = 0; s < n_syms; ++s) {
      for (int p = 0; p < kPilots; ++p) {
        Hpc[static_cast<size_t>(s) * kPilots + p] =
            Hp[static_cast<size_t>(s) * kPilots + p] * rot[static_cast<size_t>(s)];
        g += Hpc[static_cast<size_t>(s) * kPilots + p];
      }
    }
    const double np = static_cast<double>(std::max(1, n_syms)) * kPilots;
    g /= np;
    if (std::abs(g) < 1e-9) return d;  // zeros, var 1, snr -40
    for (int s = 0; s < n_syms; ++s) {
      for (int k = 0; k < kDataCarriers; ++k) {
        d.X[static_cast<size_t>(s) * kDataCarriers + k] =
            Y[static_cast<size_t>(s) * kFft + data_bins[k]] * rot[static_cast<size_t>(s)] / g;
      }
    }
    double resid = 0.0;
    for (int s = 0; s < n_syms; ++s) {
      for (int p = 0; p < kPilots; ++p) {
        resid += std::norm(Hpc[static_cast<size_t>(s) * kPilots + p] - g);
      }
    }
    d.var = std::max(resid / np / std::norm(g), 1e-12);
    double post = 0.0;
    for (const cpx& x : d.X) post += std::norm(x);
    post /= static_cast<double>(d.X.size());
    d.snr_db = 10.0 * std::log10(std::max(post / d.var - 1.0, 1e-4));
    return d;
  }

  struct Acq {
    int start = 0;
    double cfo = 0.0;
    double mag = 0.0;
  };

  // conj(FFT(zero-padded pat)) at transform length n.  A sweep correlates the
  // same preamble pattern at every carrier offset, so this transform is fixed
  // for the whole sweep: computing it once and reusing it drops one of the
  // three FFTs each offset would otherwise pay, with a bit-identical profile.
  static std::vector<cpx> conj_fft(const std::vector<cpx>& pat, int n) {
    std::vector<cpx> P(n, cpx(0.0, 0.0));
    for (size_t i = 0; i < pat.size(); ++i) P[i] = pat[i];
    fft(P, false);
    for (auto& v : P) v = std::conj(v);
    return P;
  }

  // Matched-filter profile |c[k]| = |sum_n y[n+k] conj(pat[n])| for every valid
  // k, given the pattern's precomputed conj_fft.  y is zero-padded to the same
  // length as the pattern transform, as scipy's fftconvolve: an FFT of exactly
  // the signal's length would be circular, and the preamble's tail would wrap
  // round onto the window's first lags -- precisely where the start lives.
  static std::vector<double> profile_from(const std::vector<cpx>& y, const std::vector<cpx>& Ppat,
                                          int np) {
    const int n = static_cast<int>(Ppat.size());
    std::vector<cpx> Y(n, cpx(0.0, 0.0)), C(n);
    for (size_t i = 0; i < y.size(); ++i) Y[i] = y[i];
    fft(Y, false);
    for (int i = 0; i < n; ++i) C[i] = Y[i] * Ppat[i];
    fft(C, true);
    const int limit = static_cast<int>(y.size()) - np + 1;
    std::vector<double> prof(static_cast<size_t>(std::max(0, limit)), 0.0);
    for (int i = 0; i < limit; ++i) prof[static_cast<size_t>(i)] = std::abs(C[i]);
    return prof;
  }

  // Best matched-filter lag of `pat` inside `sig` at carrier offset f:
  // c[k] = sum_n sig[n+k] conj(pat[n]), computed as IFFT(conj(FFT(pat)) * FFT(sig)).
  void corr_peak(const std::vector<cpx>& sig, const std::vector<cpx>& pat, double fs,
                 double f, int& idx, double& mag) const {
    const int n = next_pow2(static_cast<int>(sig.size()) + static_cast<int>(pat.size()));
    std::vector<cpx> P(n, cpx(0.0, 0.0)), Y(n, cpx(0.0, 0.0)), C(n);
    for (size_t i = 0; i < pat.size(); ++i) P[i] = pat[i];
    fft(P, false);
    for (auto& v : P) v = std::conj(v);
    const double w = -2.0 * kPi * f / fs;
    cpx ph(1.0, 0.0);
    const cpx rot(std::cos(w), std::sin(w));
    for (size_t i = 0; i < sig.size(); ++i) {
      Y[i] = sig[i] * ph;
      ph *= rot;
    }
    fft(Y, false);
    for (int i = 0; i < n; ++i) C[i] = Y[i] * P[i];
    fft(C, true);
    const int limit = static_cast<int>(sig.size()) - static_cast<int>(pat.size());
    mag = -1.0;
    idx = 0;
    for (int i = 0; i <= limit; ++i) {
      const double m = std::abs(C[i]);
      if (m > mag) {
        mag = m;
        idx = i;
      }
    }
  }

  // Matched filter against the preamble over a carrier-offset grid, coarse
  // then fine, like Phy.acquire -- but full rate, since correctness first.
  // Two stages, as Phy.acquire: a decimated full search over +-90 Hz to find
  // the burst, then a full-rate 1 Hz refinement on a short window around the
  // coarse peak.  A single full-rate pass over every offset costs 40 FFTs of
  // the whole capture and measured ~2x slower than the Python receiver.
  // Candidates are scored by matched filter, but verified (headerTry) at the
  // offset the channel is actually observed at: the sustained frequency offset
  // estimated from four repeatable pilot-like symbols spread over the capture.
  static constexpr int kLeadSym = 12;  // lead-in symbols: preamble, header, pilot A

  struct HeaderInfo {
    int ftype = -1;
    int mcs = -1;
    int blocks = 0;
    int payload_bits = 0;
    int seq = -1;
    int ack_bitmap = 0;
    double snr_reported = -99.0;
    int mcs_sugg = -1;
    int window_offset = 0;
  };

  struct Verified {
    int start;
    bool even;
    double cfo;
    int nom_start = 0;
  };

  // Coherent offset estimate from the four slots of the frame's own
  // structure: preamble, header and the two pilot symbol pairs.  Each slot
  // correlates over kSymLen samples centred on it at the cheap offset 0 (so
  // only a gross error would bias it), and the phases are unwrapped across
  // the slot positions and fitted for one slope.  That is the length over
  // which a single long-preamble correlation integrates, which is exactly
  // what makes long-preamble timing locate the start at the true offset.
  double pilot_offset(const std::vector<cpx>& rx) const {
    const int n = static_cast<int>(rx.size());
    const int w = kSymLen;
    if (n < w * 16) return 0.0;
    const std::vector<double> frac = {0.5, 3.0, static_cast<double>(kLeadSym) + 0.5,
                                      static_cast<double>(kLeadSym) + 9.5};
    std::vector<double> pos, ph;
    for (double f0 : frac) {
      const int centre = static_cast<int>(f0 * w);
      int best = -1;
      double best_v = -1.0;
      cpx best_acc(0.0, 0.0);
      for (int p = centre - w / 2; p <= centre; p += 4) {
        if (p < 0 || p + w > n) continue;
        cpx acc = std::inner_product(rx.begin() + p, rx.begin() + p + w, preamble.begin(),
                                     cpx(0.0, 0.0), std::plus<cpx>(),
                                     [](cpx a, cpx b) { return a * std::conj(b); });
        if (std::abs(acc) > best_v) { best_v = std::abs(acc); best = p; best_acc = acc; }
      }
      if (best < 0) continue;
      pos.push_back(best + w / 2.0);
      ph.push_back(std::arg(best_acc));
    }
    if (ph.size() < 2) return 0.0;
    // Grid search for the coarse basin, then one linear least-squares fit for
    // the slope (position is in samples, so f = slope * fs / 2pi).
    double best_f = 0.0, best_err = 1e300;
    for (int f = -96; f <= 96; ++f) {
      double err = 0.0;
      for (size_t k = 0; k < ph.size(); ++k) {
        double d = ph[k] - 2.0 * kPi * f * pos[k] / kFs;
        d -= 2.0 * kPi * std::round(d / (2.0 * kPi));
        err += d * d;
      }
      if (err < best_err) { best_err = err; best_f = f; }
    }
    double mean_p = 0.0, mean_y = 0.0;
    for (size_t k = 0; k < ph.size(); ++k) {
      mean_p += pos[k];
      mean_y += ph[k];
    }
    mean_p /= static_cast<double>(ph.size());
    mean_y /= static_cast<double>(ph.size());
    double num = 0.0, den = 0.0;
    for (size_t k = 0; k < ph.size(); ++k) {
      double d = ph[k] - 2.0 * kPi * best_f * pos[k] / kFs;
      d -= 2.0 * kPi * std::round(d / (2.0 * kPi));
      const double y = mean_y + d - 2.0 * kPi * std::round((mean_y - mean_y + d) / (2.0 * kPi));
      num += (pos[k] - mean_p) * (y - mean_y);
      den += (pos[k] - mean_p) * (pos[k] - mean_p);
    }
    if (den <= 0.0) return best_f;
    return num / den * kFs / (2.0 * kPi);
  }

  HeaderInfo header_;

  // Header CRC for one (start, offset, parity).  Returns the repeat length
  // accepted, 0 if none.  Verification is the header itself: the preamble
  // occupies start..start+2 symbols, the header follows, and the preamble's
  // Controller's rule is that a wrong lag puts the header on payload noise —
  // where a 60-bit LDPC codeword and CRC-16 pass with probability ~2^-16.
  int headerTry(const std::vector<cpx>& rx, const Verified& v, const DecodeConfig& cfg, int& start_off,
                int& mag_off) const {
    start_off = 0;
    mag_off = 0;
    const int pre_end = v.start + static_cast<int>(preamble.size());
    if (v.start < 0) return 0;
    const std::vector<cpx> rxd = derotate(rx, v.cfo);
    for (int hr : {1, 2, 4, 8, 16}) {
      if (((hr & 1) != 0) != v.even) continue;
      const int span = kHeaderSyms * hr * kSymLen;
      if (pre_end + span > static_cast<int>(rxd.size()) + 4 * kSymLen) break;
      // The header is measured on an integer number of OFDM symbols, so its
      // full-lag profile window needs no foot; it pads only past the capture.
      std::vector<cpx> seg(rxd.begin() + pre_end,
                           rxd.begin() + std::min(pre_end + span, static_cast<int>(rxd.size())));
      seg.resize(static_cast<size_t>(span), cpx(0.0, 0.0));
      if (v.start == v.nom_start || true) {
        int idx = 0;
        double mag = -1.0;
        corr_peak(seg, preamble, kFs, v.cfo, idx, mag);
        mag_off = idx;
        start_off = 0;
      }
      const Demod d = demodulate(seg, kHeaderSyms * hr);
      std::vector<double> llr = cfg.channel_llr ? symbols_to_llr(d.X, 2, d.var_c)
                                               : symbols_to_llr(d.X, 2, d.var);
      if (hr > 1) {
        const size_t per = llr.size() / hr;
        std::vector<double> summed(per, 0.0);
        for (int r = 0; r < hr; ++r)
          for (size_t i = 0; i < per; ++i) summed[i] += llr[r * per + i];
        llr = summed;
      }
      std::vector<uint8_t> bits;
      int iters = 0;
      const bool conv = header.decode(llr, 60, bits, iters);
      if (!conv || bits.size() < static_cast<size_t>(kHeaderK)) continue;
      const std::vector<uint8_t> head(bits.begin(), bits.begin() + kHeaderInfoBits);
      const std::vector<uint8_t> crc = crc16_bits(
          std::vector<uint8_t>(head.begin(), head.begin() + kHeaderPayloadBits));
      bool crc_ok = true;
      for (int i = 0; i < 16; ++i)
        if (head[kHeaderPayloadBits + i] != crc[i]) { crc_ok = false; break; }
      if (!crc_ok) continue;
      if (((head[0] << 1) | head[1]) != 2) continue;
      return hr;
    }
    return 0;
  }

  // Deep-SNR header rescue.  Mirrors halcyon/modem.py Modem._rescue_header:
  // hr candidates come from the rung table, deepest first; the CFO from a
  // multi-lag correlation over the header period, resolved on an ALIAS/128
  // grid with parabolic interpolation; the ALIAS ambiguity family scored by
  // combined-LLR energy, top 3 decoded; every acceptance CRC-gated and
  // field-checked.  rx is already derotated by the acquisition CFO.  Runs
  // only after the production per-cell loop has failed, so healthy frames
  // never pay for it.
  struct RescuedHeader {
    int ftype = 0;
    int mcs = 0;
    int blocks = 0;
    int payload_bits = 0;
    int seq = 0;
    int ack_bitmap = 0;
    int snr_code = 0;
    int sugg = 0;
    double delta = 0.0;
    double snr_db = -99.0;
    int hr = 0;
  };

  bool rescue_header(const std::vector<cpx>& rx, int h_off, RescuedHeader& out) const {
    const int hs = kHeaderSyms;
    const int per = hs * kSymLen;
    const double alias = static_cast<double>(kFs) / per;
    std::vector<int> reps;
    for (int r = 0; r < static_cast<int>(rungs.size()); ++r) {
      const int hr = header_repeat(r);
      if (std::find(reps.begin(), reps.end(), hr) == reps.end()) reps.push_back(hr);
    }
    std::sort(reps.begin(), reps.end(), std::greater<int>());
    std::vector<cpx> padded(rx);
    for (int hr : reps) {
      const int span = hs * hr * kSymLen;
      if (h_off + span > static_cast<int>(padded.size())) {
        if (h_off + span - static_cast<int>(padded.size()) > 4 * kSymLen) continue;
        padded.resize(static_cast<size_t>(h_off + span), cpx(0.0, 0.0));
      }
      const std::vector<cpx> seg(padded.begin() + h_off, padded.begin() + h_off + span);
      std::vector<double> cands;
      if (hr == 1) {
        // A single copy has no periodicity to correlate against; the scalar
        // gain alone is the deep-SNR upgrade here.
        cands.push_back(0.0);
      } else {
        // C_k = E[s_i conj(s_{i+k*PER})] rotates by exp(-2j pi f k PER/fs)
        // under a residual offset f: correlate over a +-ALIAS/2 grid.  The
        // correlation is start-invariant within the header (window shifts
        // cancel in the lag products), so no rescan is needed.
        const int nlag = hr - 1;
        std::vector<cpx> Ck(static_cast<size_t>(nlag), cpx(0.0, 0.0));
        for (int k = 1; k <= nlag; ++k) {
          cpx acc(0.0, 0.0);
          for (int i = 0; i + k * per < span; ++i) acc += seg[i] * std::conj(seg[i + k * per]);
          Ck[static_cast<size_t>(k - 1)] = acc;
        }
        const double step = alias / 128.0;
        std::vector<double> R(129, 0.0);
        int best_i = 0;
        double best_r = -1.0;
        for (int i = 0; i <= 128; ++i) {
          const double f = -alias / 2.0 + i * step;
          cpx acc(0.0, 0.0);
          for (int k = 0; k < nlag; ++k) {
            const double ph = 2.0 * kPi * f * (k + 1) * per / kFs;
            acc += Ck[static_cast<size_t>(k)] * cpx(std::cos(ph), std::sin(ph));
          }
          R[static_cast<size_t>(i)] = std::abs(acc);
          if (R[static_cast<size_t>(i)] > best_r) {
            best_r = R[static_cast<size_t>(i)];
            best_i = i;
          }
        }
        double delta0 = -alias / 2.0 + best_i * step;
        if (best_i > 0 && best_i < 128) {
          const double y0 = R[static_cast<size_t>(best_i - 1)];
          const double y1 = R[static_cast<size_t>(best_i)];
          const double y2 = R[static_cast<size_t>(best_i + 1)];
          const double den = y0 - 2.0 * y1 + y2;
          if (den != 0.0) delta0 += -0.5 * (y2 - y0) / den * step;
        }
        // The lag-phase cannot tell f from f + m*ALIAS: score the whole
        // family by combined-LLR energy and decode the top few.
        std::vector<std::pair<double, double>> scored;
        for (int mm = -9; mm <= 9; ++mm) {
          const double dd = delta0 + mm * alias;
          std::vector<cpx> segd(static_cast<size_t>(span));
          for (int i = 0; i < span; ++i) {
            const double n = static_cast<double>(h_off + i);
            const double ph = -2.0 * kPi * dd * n / kFs;
            segd[static_cast<size_t>(i)] = seg[static_cast<size_t>(i)] * cpx(std::cos(ph), std::sin(ph));
          }
          const ScalarDemod sd = demodulate_scalar(segd, hs * hr);
          const std::vector<double> llr = symbols_to_llr(sd.X, 2, sd.var);
          const size_t per_llr = llr.size() / static_cast<size_t>(hr);
          double e = 0.0;
          for (size_t i = 0; i < per_llr; ++i) {
            double s = 0.0;
            for (int r = 0; r < hr; ++r) s += llr[static_cast<size_t>(r) * per_llr + i];
            e += std::abs(s);
          }
          scored.push_back({e / static_cast<double>(per_llr), dd});
        }
        std::sort(scored.begin(), scored.end(),
                  [](const std::pair<double, double>& a, const std::pair<double, double>& b) {
                    return a.first > b.first;
                  });
        for (size_t i = 0; i < scored.size() && i < 3; ++i) cands.push_back(scored[i].second);
      }
      for (double dd : cands) {
        const std::vector<cpx> rxd = derotate(padded, dd);
        const ScalarDemod sd = demodulate_scalar(
            std::vector<cpx>(rxd.begin() + h_off, rxd.begin() + h_off + span), hs * hr);
        std::vector<double> llr = symbols_to_llr(sd.X, 2, sd.var);
        if (hr > 1) {
          const size_t per_llr = llr.size() / static_cast<size_t>(hr);
          std::vector<double> summed(per_llr, 0.0);
          for (int r = 0; r < hr; ++r)
            for (size_t i = 0; i < per_llr; ++i) summed[i] += llr[static_cast<size_t>(r) * per_llr + i];
          llr = summed;
        }
        std::vector<uint8_t> bits;
        int iters = 0;
        if (!header.decode(llr, 60, bits, iters)) continue;
        if (bits.size() < static_cast<size_t>(kHeaderK)) continue;
        const std::vector<uint8_t> head(bits.begin(), bits.begin() + kHeaderInfoBits);
        const std::vector<uint8_t> crc = crc16_bits(
            std::vector<uint8_t>(head.begin(), head.begin() + kHeaderPayloadBits));
        bool crc_ok = true;
        for (int i = 0; i < 16; ++i)
          if (head[kHeaderPayloadBits + i] != crc[i]) { crc_ok = false; break; }
        if (!crc_ok) continue;
        int pos = 0;
        auto take = [&](int width) {
          int v = 0;
          for (int i = 0; i < width; ++i) v = (v << 1) | head[pos + i];
          pos += width;
          return v;
        };
        const int version = take(2);
        const int ftype = take(2);
        const int mcs_hdr = take(5);
        const int blocks = take(6);
        const int payload_bits = take(16);
        const int seq = take(8);
        const int bitmap = take(12);
        const int snr_code = take(5);
        const int sugg = take(4);
        if (version != 2 || mcs_hdr >= static_cast<int>(rungs.size()) || blocks > kMaxBlocks)
          continue;
        out.ftype = ftype;
        out.mcs = mcs_hdr;
        out.blocks = blocks;
        out.payload_bits = payload_bits;
        out.seq = seq;
        out.ack_bitmap = bitmap;
        out.snr_code = snr_code;
        out.sugg = sugg;
        out.delta = dd;
        out.snr_db = sd.snr_db;
        out.hr = hr;
        return true;
      }
    }
    return false;
  }

  bool acquire(const std::vector<cpx>& rx, Acq& out, const DecodeConfig& cfg) {
    const int np = static_cast<int>(preamble.size());
    if (static_cast<int>(rx.size()) < np + 8) return false;

    // A dense full-rate search over the first 9 symbols: on every capture
    // measured, the outcome sat within a few samples of this window's start,
    // and the full 7-symbol preamble is long enough that its peak at the right
    // offset is unambiguous (the 2-symbol coarse peaks are not).
    const int wend = std::min(static_cast<int>(rx.size()), 3 * kSymLen + 9 * kSymLen);
    const std::vector<cpx> lead(rx.begin(), rx.begin() + wend);
    double best_m = -1.0, lead_f = 0.0;
    int lead_at = 0;
    // The preamble pattern and the transform length are fixed across this
    // sweep, so its conjugate FFT is hoisted out of the 181-offset loop.
    const std::vector<cpx> lead_pat = conj_fft(preamble, next_pow2(static_cast<int>(lead.size()) + np));
    for (double f = -90.0; f <= 90.0 + 1e-9; f += 1.0) {
      const double w0 = -2.0 * kPi * f / kFs;
      std::vector<cpx> y(lead.size());
      cpx r(1.0, 0.0);
      const cpx step(std::cos(w0), std::sin(w0));
      for (size_t i = 0; i < lead.size(); ++i) {
        y[i] = lead[i] * r;
        r *= step;
      }
      const std::vector<double> prof = profile_from(y, lead_pat, np);
      for (size_t l = 0; l < prof.size(); ++l)
        if (prof[l] > best_m) {
          best_m = prof[l];
          lead_at = static_cast<int>(l);
          lead_f = f;
        }
    }
    if (debug_on())
      std::fprintf(stderr, "[lead] strongest start=%d cfo=%.1f mag=%.3g\n", lead_at, lead_f, best_m);

    constexpr int dec = 4;
    std::vector<cpx> rxd((rx.size() + dec - 1) / dec, cpx(0.0, 0.0));
    for (size_t i = 0; i < rx.size(); ++i) rxd[i / dec] += rx[i];
    for (auto& v : rxd) v /= dec;
    std::vector<cpx> pred((np + dec - 1) / dec, cpx(0.0, 0.0));
    for (int i = 0; i < np; ++i) pred[i / dec] += preamble[i];
    for (auto& v : pred) v /= dec;

    // Every coarse pass's profile, combined lag-by-lag with max, exactly as
    // Phy.acquire keeps `combined`.  Taking the global maximum alone locks onto
    // a mid-frame lag on a faded capture (the frame's own tail correlates about
    // as well against the 2-symbol pseudo-random preamble as the preamble
    // does), so the earliest strong lag is chosen below.
    // The recording must be dense: the true start wins its argmax only on
    // clean captures, and an argmax-only combined never records it at depth,
    // so the earliest-peak rule would anchor the fine window on a noise lag
    // and miss the frame entirely (measured: r32 at -14 dB locked +1145
    // samples off, r64 at -18 dB +7636).
    double best = -1.0;
    int i0 = 0;
    std::vector<double> combined;
    const std::vector<cpx> coarse_pat =
        conj_fft(pred, next_pow2(static_cast<int>(rxd.size()) + static_cast<int>(pred.size())));
    for (double f = -90.0; f <= 90.0 + 1e-9; f += 8.0) {
      const double w0 = -2.0 * kPi * f / (kFs / dec);
      std::vector<cpx> y(rxd.size());
      cpx r(1.0, 0.0);
      const cpx step(std::cos(w0), std::sin(w0));
      for (size_t i = 0; i < rxd.size(); ++i) {
        y[i] = rxd[i] * r;
        r *= step;
      }
      const std::vector<double> prof =
          profile_from(y, coarse_pat, static_cast<int>(pred.size()));
      if (combined.size() < prof.size()) combined.resize(prof.size(), 0.0);
      double mag = -1.0;
      for (size_t l = 0; l < prof.size(); ++l) {
        if (prof[l] > combined[l]) combined[l] = prof[l];
        if (prof[l] > mag) mag = prof[l];
      }
      if (mag > best) best = mag;
    }
    if (best <= 0.0) return false;
    // The earliest lag that is at least half as strong as the best, as
    // Phy.acquire does: on a faded capture the global maximum is often a
    // mid-frame lag, and the frame's real start is flattened to ~half its
    // strength but still the earliest one past the threshold.
    i0 = 0;
    for (size_t l = 0; l < combined.size(); ++l) {
      if (combined[l] >= 0.5 * best) { i0 = static_cast<int>(l); break; }
    }

    const int start0 = i0 * dec;
    const int lo = std::max(0, start0 - 3 * kSymLen);
    const int hi = std::min(static_cast<int>(rx.size()), start0 + 4 * kSymLen);
    if (hi - lo < np) return false;
    // A null lead put the coarse window on a 0.0-stuffed position with no
    // match; where the full-rate lead found a stronger one, keep its window.
    if (best_m > best) {
      i0 = lead_at / dec;
      best = best_m;
    }
    std::vector<cpx> seg(rx.begin() + lo, rx.begin() + hi);
    const int nvalid = static_cast<int>(seg.size()) - np + 1;
    if (nvalid <= 0) return false;

    // Fine: every offset at full rate over the whole range, as Phy.acquire
    // does, but keeping every distinct local maximum rather than only the
    // global one.  A wrong hypothesis cannot put its peak at the legitimate
    // boundary -- where the whole preamble actually lies -- but a correct one
    // lands 0..2 symbols into the window.  Each survivor becomes a candidate
    // start for acquire_candidates to verify.
    // Candidates are local maxima over the whole time window, not per offset.
    // A profile is periodic in lag at a wrong offset, so per-offset maxima can
    // all miss the real start; the maximum over offsets does not.
    std::vector<double> combined2;
    // Best CFO per position: the unverified-start fallback below reports it,
    // as the Python fine stage does.
    std::vector<double> fine_f;
    // As in the lead sweep: hoist the preamble's conjugate FFT out of the
    // 181-offset loop (pattern and transform length are fixed here).
    const std::vector<cpx> fine_pat = conj_fft(preamble, next_pow2(static_cast<int>(seg.size()) + np));
    for (double f = -90.0; f <= 90.0 + 1e-9; f += 1.0) {
      const double w = -2.0 * kPi * f / kFs;
      std::vector<cpx> y(seg.size());
      cpx ph(1.0, 0.0);
      const cpx rot(std::cos(w), std::sin(w));
      for (size_t i = 0; i < seg.size(); ++i) {
        y[i] = seg[i] * ph;
        ph *= rot;
      }
      const std::vector<double> prof = profile_from(y, fine_pat, np);
      if (combined2.size() < prof.size()) {
        combined2.resize(prof.size(), 0.0);
        fine_f.resize(prof.size(), 0.0);
      }
      for (size_t l = 0; l < prof.size(); ++l)
        if (prof[l] > combined2[l]) {
          combined2[l] = prof[l];
          fine_f[l] = f;
        }
    }
    std::vector<Acq> cands;
    const int min_gap = 2 * kSymLen;
    for (int l = 1; l + 1 < nvalid; ++l) {
      if (!(combined2[l] >= combined2[l - 1] && combined2[l] >= combined2[l + 1])) continue;
      const int at = lo + l;
      bool near = false;
      for (const Acq& c : cands)
        if (std::abs(c.start - at) < min_gap) { near = true; break; }
      if (near) continue;
      cands.push_back({at, 0.0, combined2[l]});
    }
    if (cands.empty()) return false;
    if (debug_on()) {
      std::stable_sort(cands.begin(), cands.end(), [](const Acq& x, const Acq& y) {
        return x.mag > y.mag;
      });
      for (size_t k = 0; k < cands.size() && k < 6; ++k)
        std::fprintf(stderr, "[cand] rank %zu start=%d mag=%.4g\n", k, cands[k].start, cands[k].mag);
    } else {
      std::stable_sort(cands.begin(), cands.end(), [](const Acq& x, const Acq& y) {
        return x.mag > y.mag;
      });
    }
    constexpr size_t kMaxCandidates = 24;
    if (cands.size() > kMaxCandidates) cands.resize(kMaxCandidates);
    top_ = cands;

    // Verify, strongest first, at the lead window's offset and a +-3 Hz trim:
    // the header is 3 symbols long, so it tolerates a few Hz but not 8.  Both
    // header parities are tried because a start a symbol off flips which half
    // the header occupies.
    {
      // Lead first (a full 7-symbol correlation is the least ambiguous match
      // available), then the candidate nearest to it, then the rest by strength.
      std::vector<std::pair<double, Acq>> order;
      order.push_back({0.0, {lead_at, lead_f, best_m}});
      for (size_t k = 0; k < cands.size(); ++k) {
        if (std::abs(cands[k].start - lead_at) < 2 * kSymLen) continue;
        const bool near = k == 0 || std::abs(cands[k].start - lead_at) < std::abs(cands.front().start - lead_at);
        order.push_back({near ? 1.0 : 2.0 + static_cast<double>(k), cands[k]});
      }
      // Trim order matters: the header decodes across the whole +-3 Hz trim
      // (it is short, coded and repeated), so verifying in sweep order locks
      // onto -3 Hz on a zero-CFO frame and derotates the payload by a ramp
      // that destroys subcarrier orthogonality -- QPSK survives it, 16QAM and
      // above do not.  Try the lead's own offset first and widen symmetrically.
      for (const auto& cand : order) {
        for (int even = 1; even >= 0; --even) {
          for (const int df : {0, -1, 1, -2, 2, -3, 3}) {
            const Verified v{cand.second.start, even != 0, lead_f + df, cand.second.start};
            int so = 0, mo = 0;
            if (headerTry(rx, v, cfg, so, mo) == 0) continue;
            header_ = HeaderInfo{};
            header_.window_offset = mo;
            if (debug_on())
              std::fprintf(stderr, "[acq] verified: start=%d cfo=%.1f (lead %.1f) window_offset=%d\n",
                           v.start, v.cfo, lead_f, mo);
            verified_ = v;
            has_verified_ = true;
            out = {v.start, v.cfo, cand.second.mag};
            return true;
          }
        }
      }
    }
    // Nothing verified: at depth the verification itself is the limit -- the
    // per-cell header LDPC dies on estimation noise, not on the code.  Return
    // the structural start anyway, the earliest peak at least half the
    // fine-window maximum (the rule Phy.acquire's fine stage uses), so
    // receive()'s production loop and the deep-SNR rescue still get the
    // frame.  The Python receiver's acquire is a pure correlator and behaves
    // the same way; without this fallback the C++ receiver lost every frame
    // below about -10 dB at acquisition.
    double wmax2 = -1.0;
    for (double v : combined2) wmax2 = std::max(wmax2, v);
    if (wmax2 > 0.0) {
      for (size_t l = 0; l < combined2.size(); ++l) {
        if (combined2[l] >= 0.5 * wmax2) {
          out = {lo + static_cast<int>(l), fine_f[l], combined2[l]};
          return true;
        }
      }
    }
    return false;
  }

  Verified verified_{0, true, 0.0};
  bool has_verified_ = false;

  // The candidates from the last successful acquire(), strongest first.
  const std::vector<Acq>& last_candidates() const { return top_; }

  std::vector<Acq> top_;

  std::vector<cpx> derotate(const std::vector<cpx>& rx, double cfo) const {
    std::vector<cpx> out(rx.size());
    const double w = -2.0 * kPi * cfo / kFs;
    for (size_t i = 0; i < rx.size(); ++i) out[i] = rx[i] * std::exp(cpx(0.0, w * i));
    return out;
  }

  std::vector<uint8_t> header_info(int ftype, int mcs_i, int blocks, int payload_bits, int seq,
                                   int ack_bitmap, int snr_code, int mcs_sugg) const {
    std::vector<uint8_t> body;
    auto put = [&](int value, int width) {
      for (int i = width - 1; i >= 0; --i) body.push_back(static_cast<uint8_t>((value >> i) & 1));
    };
    put(2, 2);              // version
    put(ftype, 2);
    put(mcs_i, 5);
    put(blocks, 6);
    put(payload_bits, 16);
    put(seq & 0xFF, 8);
    put(ack_bitmap & 0xFFF, 12);
    put(snr_code & 0x1F, 5);
    put(mcs_sugg & 0x0F, 4);
    std::vector<uint8_t> crc = crc16_bits(body);
    body.insert(body.end(), crc.begin(), crc.end());
    return body;
  }

  std::vector<uint8_t> encode_header(const std::vector<uint8_t>& info) const {
    std::vector<uint8_t> padded(header.k, 0);
    for (size_t i = 0; i < info.size() && i < padded.size(); ++i) padded[i] = info[i];
    return header.encode(padded);
  }

  int header_repeat(int rung) const {
    const RungMeta& m = rungs[rung];
    const int base = std::max(1, m.rep);
    if (kHeaderSyms >= 4) return base;
    return base * std::max(1, m.block_mult);
  }

  // bits -> QAM symbols, carrier-major within each symbol
  std::vector<cpx> bits_to_symbols(const std::vector<uint8_t>& bits, int bps, int n_syms) const {
    Qam q(bps);
    std::vector<cpx> out(static_cast<size_t>(n_syms) * kDataCarriers);
    for (int s = 0; s < n_syms; ++s) {
      for (int d = 0; d < kDataCarriers; ++d) {
        const size_t at = (static_cast<size_t>(s) * kDataCarriers + d) * bps;
        out[static_cast<size_t>(s) * kDataCarriers + d] = q.map(&bits[at]);
      }
    }
    return out;
  }

  std::vector<double> symbols_to_llr(const std::vector<cpx>& X, int bps, double var) const {
    Qam q(bps);
    std::vector<double> out(X.size() * bps);
    std::vector<double> tmp(bps);
    for (size_t i = 0; i < X.size(); ++i) {
      q.demap(X[i], var, tmp.data());
      for (int j = 0; j < bps; ++j) out[i * bps + j] = tmp[j];
    }
    return out;
  }

  std::vector<double> symbols_to_llr(const std::vector<cpx>& X, int bps,
                                     const std::vector<double>& var) const {
    Qam q(bps);
    std::vector<double> out(X.size() * bps);
    std::vector<double> tmp(bps);
    for (size_t i = 0; i < X.size(); ++i) {
      const double v = i < var.size() ? var[i] : 1.0;
      q.demap(X[i], v, tmp.data());
      for (int j = 0; j < bps; ++j) out[i * bps + j] = tmp[j];
    }
    return out;
  }
};

// --------------------------------------------------------------------- Modem

Modem::Modem(const std::string& data_path) : impl_(std::make_shared<Impl>()) {
  std::string path = data_path;
  if (path.empty()) path = "cpp/data/wide.bin";
  impl_->load(path);
}

int Modem::rung_count() const { return static_cast<int>(impl_->rungs.size()); }

Modem::RungInfo Modem::rung(int idx) const {
  const RungMeta& m = impl_->rungs.at(static_cast<size_t>(idx));
  RungInfo out;
  out.name = m.name;
  out.bps = m.bps;
  out.n = m.n;
  out.k = m.k;
  out.rep = m.rep;
  out.block_mult = m.block_mult;
  out.uncoded = m.uncoded;
  out.max_bytes = static_cast<double>(m.k - 16) * kMaxBlocks / 8.0;
  return out;
}

double Modem::sample_rate() const { return kFs; }

bool Modem::cir_solve_selftest() {
  // Deterministic diagonally-dominant complex system with a non-trivial
  // known solution: b = A*x0, solve, compare.  With the pass-by-value bug
  // this guards against, the "solution" is the original rhs and the error
  // is O(|A|*|x0|) -- caught here instead of by a fading parity capture.
  auto rnd = [] {
    static uint64_t s = 0xC1B27C11ULL;
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<double>(s >> 11) / 9007199254740992.0;
  };
  const int n = 26;  // the CIR normal-equation size (2*K, K=13)
  std::vector<cpx> A(static_cast<size_t>(n) * n), x0(n), b(n);
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j)
      A[static_cast<size_t>(i) * n + j] = cpx(rnd() - 0.5, rnd() - 0.5) * 0.2;
    A[static_cast<size_t>(i) * n + i] = cpx(3.0 + rnd(), rnd() - 0.5);
    x0[i] = cpx(rnd() * 20.0 - 10.0, rnd() * 20.0 - 10.0);
  }
  for (int i = 0; i < n; ++i) {
    cpx acc(0.0, 0.0);
    for (int j = 0; j < n; ++j)
      acc += A[static_cast<size_t>(i) * n + j] * x0[j];
    b[i] = acc;
  }
  if (!Impl::cir_solve(A, b)) return false;
  double err = 0.0;
  for (int i = 0; i < n; ++i) err = std::max(err, std::abs(b[i] - x0[i]));
  return err < 1e-8;
}

void Modem::set_decode(const DecodeConfig& cfg) {
  decode_cfg_ = cfg;
  decode_cfg_.max_iter = std::max(1, decode_cfg_.max_iter);
  decode_cfg_.ms_scale = clampd(decode_cfg_.ms_scale, 0.1, 1.2);
  decode_cfg_.osd_flips = std::max(0, std::min(2, decode_cfg_.osd_flips));
  decode_cfg_.osd_window = std::max(1, decode_cfg_.osd_window);
  impl_->cir_equalize = decode_cfg_.cir_equalize;
}

Built Modem::build(const std::string& text, int mcs_i, int seq) const {
  const Impl& im = *impl_;
  if (mcs_i < 0 || mcs_i >= static_cast<int>(im.rungs.size())) {
    throw std::runtime_error("no such rung: " + std::to_string(mcs_i));
  }
  const RungMeta& m = im.rungs[mcs_i];
  Built out;
  out.mcs = mcs_i;

  const std::vector<uint8_t> bits = bytes_to_bits(text);
  const int cap = m.k - 16;
  const int blocks = bits.empty() ? 0 : static_cast<int>((bits.size() + cap - 1) / cap);
  if (blocks > kMaxBlocks) {
    throw std::runtime_error("payload needs " + std::to_string(blocks) + " blocks, max is " +
                             std::to_string(kMaxBlocks));
  }
  out.blocks = blocks;

  std::vector<cpx> pay;
  if (blocks > 0) {
    std::vector<uint8_t> flat;
    flat.reserve(static_cast<size_t>(blocks) * m.n);
    for (int b = 0; b < blocks; ++b) {
      std::vector<uint8_t> info(m.k, 0);
      for (int i = 0; i < cap; ++i) {
        const size_t at = static_cast<size_t>(b) * cap + i;
        info[i] = at < bits.size() ? bits[at] : 0;
      }
      std::vector<uint8_t> payload_part(info.begin(), info.begin() + cap);
      const std::vector<uint8_t> crc = crc16_bits(payload_part);
      for (int i = 0; i < 16; ++i) info[cap + i] = crc[i];

      std::vector<uint8_t> cw;
      if (m.uncoded) {
        cw = info;
      } else {
        cw = im.codes[mcs_i].encode(info);
      }
      // repetition: the codeword is sent rep times and the LLRs are summed
      for (int r = 0; r < std::max(1, m.rep); ++r) {
        flat.insert(flat.end(), cw.begin(), cw.end());
      }
    }
    const std::vector<int> perm = im.perm_for(mcs_i, blocks);
    std::vector<uint8_t> interleaved(flat.size());
    for (size_t i = 0; i < flat.size(); ++i) interleaved[i] = flat[perm[i]];
    const int n_syms = blocks * kSymsPerBlock * std::max(1, m.block_mult) * std::max(1, m.rep);
    const std::vector<cpx> syms = im.bits_to_symbols(interleaved, m.bps, n_syms);
    pay = im.modulate(syms, n_syms);
  }

  const std::vector<uint8_t> hdr = im.header_info(0, mcs_i, blocks, static_cast<int>(bits.size()),
                                                  seq, 0, 0, 0);
  const std::vector<uint8_t> cw = im.encode_header(hdr);
  const std::vector<cpx> hsyms = im.bits_to_symbols(cw, 2, kHeaderSyms);
  std::vector<cpx> hdr_wave = im.modulate(hsyms, kHeaderSyms);
  const int rep = im.header_repeat(mcs_i);
  std::vector<cpx> hdr_all;
  for (int r = 0; r < rep; ++r) hdr_all.insert(hdr_all.end(), hdr_wave.begin(), hdr_wave.end());

  out.wave.reserve(im.preamble.size() + hdr_all.size() + pay.size());
  out.wave.insert(out.wave.end(), im.preamble.begin(), im.preamble.end());
  out.wave.insert(out.wave.end(), hdr_all.begin(), hdr_all.end());
  out.wave.insert(out.wave.end(), pay.begin(), pay.end());
  out.airtime_s = static_cast<double>(out.wave.size()) / kFs;
  return out;
}

Result Modem::receive(const std::vector<cpx>& rx_in) const {
  Impl& im = *impl_;
  Result res;
  if (rx_in.empty()) return res;
  Impl::Acq acq;
  if (!im.acquire(rx_in, acq, decode_cfg_)) return res;
  res.sync_ok = true;
  res.cfo_hz = acq.cfo;
  res.sample_start = acq.start;
  if (debug_on()) {
    std::fprintf(stderr, "[acq] start=%d cfo=%.2f Hz of %zu samples\n", acq.start, acq.cfo,
                 rx_in.size());
  }
  std::vector<cpx> rx = im.derotate(rx_in, acq.cfo);
  const int h_off = acq.start + kPreambleSyms * kSymLen;

  // The sender may have repeated the header by the payload's repetition and
  // block length, which the receiver cannot know yet: try each, let the CRC
  // settle it.
  // Acquire already verified this start against the full preamble and the
  // header's LDPC + CRC-16 at the pilot-estimated carrier offset, so decode
  // the header there rather than re-searching offsets on the window.
  int hdr_payload_bits = 0;
  bool got = false;
  {
    const int pre_end = acq.start + static_cast<int>(im.preamble.size());
    for (int hr : {1, 2, 4, 8, 16}) {
      const int span = kHeaderSyms * hr * kSymLen;
      if (pre_end + span > static_cast<int>(rx.size())) {
        if (pre_end + span - static_cast<int>(rx.size()) > 4 * kSymLen) break;
        rx.resize(pre_end + span, cpx(0.0, 0.0));
      }
      const std::vector<cpx> seg(rx.begin() + pre_end, rx.begin() + pre_end + span);
      const Impl::Demod d = im.demodulate(seg, kHeaderSyms * hr);
      std::vector<double> llr = decode_cfg_.channel_llr ? im.symbols_to_llr(d.X, 2, d.var_c)
                                                       : im.symbols_to_llr(d.X, 2, d.var);
      if (hr > 1) {
        const size_t per = llr.size() / hr;
        std::vector<double> summed(per, 0.0);
        for (int r = 0; r < hr; ++r)
          for (size_t i = 0; i < per; ++i) summed[i] += llr[r * per + i];
        llr = summed;
      }
      std::vector<uint8_t> bits;
      int iters = 0;
      const bool conv = im.header.decode(llr, 60, bits, iters);
      if (debug_on())
        std::fprintf(stderr, "[hdr] hr=%d var=%.3g snr=%.1f converged=%d iters=%d\n", hr, d.var,
                     d.snr_db, static_cast<int>(conv), iters);
      res.header_iters = iters;
      if (bits.size() < static_cast<size_t>(kHeaderK)) continue;
      const std::vector<uint8_t> head(bits.begin(), bits.begin() + kHeaderInfoBits);
      const std::vector<uint8_t> crc = crc16_bits(
          std::vector<uint8_t>(head.begin(), head.begin() + kHeaderPayloadBits));
      bool crc_ok = true;
      for (int i = 0; i < 16; ++i)
        if (head[kHeaderPayloadBits + i] != crc[i]) { crc_ok = false; break; }
      if (!crc_ok) continue;
      int pos = 0;
      auto take = [&](int width) {
        int v = 0;
        for (int i = 0; i < width; ++i) v = (v << 1) | head[pos + i];
        pos += width;
        return v;
      };
      const int version = take(2);
      const int ftype = take(2);
      const int mcs_hdr = take(5);
      const int blocks = take(6);
      const int payload_bits = take(16);
      const int seq = take(8);
      const int bitmap = take(12);
      const int snr_code = take(5);
      const int sugg = take(4);
      if (version != 2 || mcs_hdr >= static_cast<int>(im.rungs.size())) continue;
      res.ftype = ftype;
      res.mcs = mcs_hdr;
      res.blocks = blocks;
      res.seq = seq;
      res.ack_bitmap = bitmap;
      res.snr_reported = static_cast<double>(snr_code) - 8.0;
      res.mcs_sugg = sugg;
      res.snr_db = d.snr_db;
      res.header_ok = true;
      hdr_payload_bits = payload_bits;
      got = true;
      break;
    }
  }
  // Deep-SNR fallback: the per-cell loop above is the right equaliser
  // everywhere the channel supports it; below the rungs' floors the header
  // dies on estimation noise, not on the code.  Rescue runs only here, so
  // ordinary frames never pay for it, and every acceptance is CRC-gated.
  // Mirrors halcyon/modem.py: the rescue re-derives the CFO over the ALIAS
  // family and derotates the whole capture by the delta it picks.
  bool rescued = false;
  if (!got) {
    Impl::RescuedHeader rh;
    if (im.rescue_header(rx, h_off, rh)) {
      got = true;
      rescued = true;
      res.ftype = rh.ftype;
      res.mcs = rh.mcs;
      res.blocks = rh.blocks;
      res.seq = rh.seq;
      res.ack_bitmap = rh.ack_bitmap;
      res.snr_reported = static_cast<double>(rh.snr_code) - 8.0;
      res.mcs_sugg = rh.sugg;
      res.snr_db = rh.snr_db;
      res.header_ok = true;
      hdr_payload_bits = rh.payload_bits;
      rx = im.derotate(rx, rh.delta);
      res.cfo_hz += rh.delta;
      if (debug_on())
        std::fprintf(stderr,
                     "[rescue] hr=%d delta=%.2f Hz snr=%.1f mcs=%d blocks=%d\n", rh.hr, rh.delta,
                     rh.snr_db, rh.mcs, rh.blocks);
    }
  }
  if (!got) return res;
  if (res.ftype != 0 || res.blocks == 0) return res;

  const RungMeta& m = im.rungs[res.mcs];
  const int rep = std::max(1, m.rep);
  const int p_off = h_off + kHeaderSyms * im.header_repeat(res.mcs) * kSymLen;
  const int n_syms = res.blocks * kSymsPerBlock * std::max(1, m.block_mult) * rep;
  const int need = p_off + n_syms * kSymLen;
  if (need > static_cast<int>(rx.size())) {
    if (need - static_cast<int>(rx.size()) > kSymLen) {
      res.blocks_ok.assign(res.blocks, false);
      return res;
    }
    rx.resize(need, cpx(0.0, 0.0));
  }
  std::vector<cpx> seg(rx.begin() + p_off, rx.begin() + need);

  const std::vector<int> perm = im.perm_for(res.mcs, res.blocks);
  const int cap = m.k - 16;

  // De-interleave + per-block repetition sum + decode + CRC gate for one LLR
  // source.  The production path and both scalar-G retries share this, so
  // "keep whichever decoded more" compares like with like.
  auto decode_blocks = [&](const std::vector<double>& llr) {
    std::vector<double> flat(llr.size());
    if (debug_on()) {
      int pmax = -1;
      for (int v : perm) pmax = std::max(pmax, v);
      std::fprintf(stderr,
                   "[pay] mcs=%d blocks=%d n=%d k=%d rep=%d n_syms=%d llr=%zu perm=%zu perm_max=%d\n",
                   res.mcs, res.blocks, m.n, m.k, rep, n_syms, llr.size(), perm.size(), pmax);
    }
    for (size_t i = 0; i < llr.size() && i < perm.size(); ++i) flat[perm[i]] = llr[i];

    std::vector<std::vector<uint8_t>> chunks(res.blocks);
    std::vector<bool> ok_flags(res.blocks, false);
    for (int b = 0; b < res.blocks; ++b) {
    std::vector<double> block_llr(m.n, 0.0);
    if (rep > 1) {
      const int per = m.n / rep;
      for (int r = 0; r < rep; ++r) {
        for (int i = 0; i < per; ++i) {
          block_llr[i] += flat[static_cast<size_t>(b) * m.n + static_cast<size_t>(r) * per + i];
        }
      }
    } else {
      for (int i = 0; i < m.n; ++i) {
        block_llr[i] = flat[static_cast<size_t>(b) * m.n + i];
      }
    }
    std::vector<uint8_t> bits;
    if (m.uncoded) {
      bits.assign(block_llr.begin(), block_llr.end());
      for (auto& v : bits) v = v < 0.0 ? 1 : 0;
    } else {
      int iters = 0;
      Code::DecodeOpts dopts;
      dopts.max_iter = decode_cfg_.max_iter;
      dopts.min_sum = decode_cfg_.min_sum;
      dopts.ms_scale = decode_cfg_.ms_scale;
      dopts.osd_flips = decode_cfg_.osd_flips;
      dopts.osd_window = decode_cfg_.osd_window;
      const int cap_bits = cap;
      auto crc_ok = [&](const std::vector<uint8_t>& cw) {
        if (static_cast<int>(cw.size()) < m.k) return false;
        const std::vector<uint8_t> body(cw.begin(), cw.begin() + cap_bits);
        const std::vector<uint8_t> want = crc16_bits(body);
        for (int i = 0; i < 16; ++i) {
          if (cw[cap_bits + i] != want[i]) return false;
        }
        return true;
      };
      im.codes[res.mcs].decode(block_llr, dopts, bits, iters, crc_ok);
    }
    if (static_cast<int>(bits.size()) < m.k) bits.resize(m.k, 0);
    std::vector<uint8_t> chunk(bits.begin(), bits.begin() + cap);
    const std::vector<uint8_t> crc = crc16_bits(chunk);
    bool ok = true;
    for (int i = 0; i < 16; ++i) {
      if (bits[cap + i] != crc[i]) {
        ok = false;
        break;
      }
    }
      ok_flags[b] = ok;
      if (ok) chunks[b] = chunk;
    }
    return std::make_pair(ok_flags, chunks);
  };
  auto count_ok = [](const std::vector<bool>& v) {
    return static_cast<int>(std::count(v.begin(), v.end(), true));
  };

  std::vector<bool> ok_flags;
  std::vector<std::vector<uint8_t>> chunks;
  if (rescued) {
    // Deep-SNR fallback equaliser: ONE coherent gain over the whole window
    // (see rescue_header).  If the flat model buys no block at all the path
    // is dispersive rather than deep -- retry the production per-cell
    // equaliser at the rescued CFO and keep whichever decoded more (measured
    // on channel.py's moderate/poor paths: per-cell recovers what scalar
    // cannot).  The reported S/N follows the last equaliser that ran, as in
    // the Python receiver.
    const Impl::ScalarDemod sd = im.demodulate_scalar(seg, n_syms);
    auto best = decode_blocks(im.symbols_to_llr(sd.X, m.bps, sd.var));
    double snr_now = sd.snr_db;
    if (count_ok(best.first) == 0) {
      const Impl::Demod dc = im.demodulate(seg, n_syms);
      const std::vector<double> llr2 = decode_cfg_.channel_llr
                                           ? im.symbols_to_llr(dc.X, m.bps, dc.var_c)
                                           : im.symbols_to_llr(dc.X, m.bps, dc.var);
      auto alt = decode_blocks(llr2);
      if (count_ok(alt.first) > count_ok(best.first)) best = std::move(alt);
      snr_now = dc.snr_db;
    }
    ok_flags = std::move(best.first);
    chunks = std::move(best.second);
    res.snr_db = std::isfinite(snr_now) ? snr_now : res.snr_db;
  } else {
    const Impl::Demod d = im.demodulate(seg, n_syms);
    res.snr_db = std::isfinite(d.snr_db) ? d.snr_db : res.snr_db;
    const std::vector<double> llr = decode_cfg_.channel_llr
                                        ? im.symbols_to_llr(d.X, m.bps, d.var_c)
                                        : im.symbols_to_llr(d.X, m.bps, d.var);
    auto best = decode_blocks(llr);
    if (count_ok(best.first) < res.blocks) {
      // The header decoded but blocks are missing: at these depths the
      // per-cell payload equaliser is noise-dominated even when the header's
      // repetition carried it.  A partial burst is a lost frame downstream
      // (the payload comes up short), so take one scalar-G look at the same
      // CFO before writing it off -- CRC-gated per block, kept only if it
      // decodes more.
      const Impl::ScalarDemod sd = im.demodulate_scalar(seg, n_syms);
      auto alt = decode_blocks(im.symbols_to_llr(sd.X, m.bps, sd.var));
      if (count_ok(alt.first) > count_ok(best.first)) {
        best = std::move(alt);
        res.snr_db = std::isfinite(sd.snr_db) ? sd.snr_db : res.snr_db;
      }
    }
    ok_flags = std::move(best.first);
    chunks = std::move(best.second);
  }
  res.blocks_ok = std::move(ok_flags);
  // A partial frame is not reassembled: a hole in the middle would silently
  // shift every following bit.  The ARQ layer resends, so report it as failed.
  res.ok = std::all_of(res.blocks_ok.begin(), res.blocks_ok.end(), [](bool v) { return v; });
  if (res.ok) {
    std::vector<uint8_t> all_bits;
    for (const auto& c : chunks) all_bits.insert(all_bits.end(), c.begin(), c.end());
    if (hdr_payload_bits > 0 &&
        all_bits.size() > static_cast<size_t>(hdr_payload_bits)) {
      all_bits.resize(static_cast<size_t>(hdr_payload_bits));
    }
    res.payload = bits_to_bytes(all_bits);
  }
  return res;
}

// ------------------------------------------------------------------------ I/O

std::vector<cpx> read_iq(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::runtime_error("cannot open " + path);
  std::vector<float> raw;
  in.seekg(0, std::ios::end);
  const std::streamoff bytes = in.tellg();
  in.seekg(0, std::ios::beg);
  raw.resize(static_cast<size_t>(bytes) / sizeof(float));
  in.read(reinterpret_cast<char*>(raw.data()), bytes);
  std::vector<cpx> out(raw.size() / 2);
  for (size_t i = 0; i < out.size(); ++i) out[i] = cpx(raw[2 * i], raw[2 * i + 1]);
  return out;
}

void write_iq(const std::string& path, const std::vector<cpx>& wave) {
  std::ofstream out(path, std::ios::binary);
  if (!out) throw std::runtime_error("cannot write " + path);
  for (const cpx& v : wave) {
    const float pair[2] = {static_cast<float>(v.real()), static_cast<float>(v.imag())};
    out.write(reinterpret_cast<const char*>(pair), sizeof(pair));
  }
}

}  // namespace halcyon
