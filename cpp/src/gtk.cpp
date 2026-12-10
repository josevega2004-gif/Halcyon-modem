// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Halcyon contributors
//
// halcyon-gtk -- an alternate station console in a GTK 4 window.
//
// Like halcyon-tui and the Qt window, this is a client of the Python console's
// loopback JSON API, not a second modem.  It exists for stations that have GTK
// 4 but not Qt, and it deliberately follows the same operator layout: status
// rows, the receiver spectrum or last burst's waterfall, a transcript, and the
// controls needed to work the station.
//
//   make -C cpp gtk
//   python -m halcyon.ui --port 8730
//   ./cpp/build/halcyon-gtk --url http://127.0.0.1:8730

#include <gtk/gtk.h>
#include <gsk/gsk.h>

#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

// ----------------------------------------------------------------------- JSON
// The console answers small, well-formed documents.  A full parser is overkill
// but string search is not a parser; this keeps typed access honest.  It is the
// same shape the terminal front end uses.
struct Json {
  enum class Type { Null, Bool, Number, String, Array, Object };

  Type type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  std::string text;
  std::vector<Json> items;
  std::vector<std::pair<std::string, Json>> fields;

  const Json* get(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    for (const auto& field : fields) {
      if (field.first == key) return &field.second;
    }
    return nullptr;
  }

  const Json& at(const std::string& key) const {
    static const Json missing;
    const Json* found = get(key);
    return found == nullptr ? missing : *found;
  }

  const Json& at(std::size_t index) const {
    static const Json missing;
    return index < items.size() ? items[index] : missing;
  }

  std::string get_str(const std::string& key, const std::string& fallback = "") const {
    const Json* found = get(key);
    return found != nullptr && found->type == Type::String ? found->text : fallback;
  }

  double get_num(const std::string& key, double fallback = 0.0) const {
    const Json* found = get(key);
    return found != nullptr && found->type == Type::Number ? found->number : fallback;
  }

  bool get_bool(const std::string& key, bool fallback = false) const {
    const Json* found = get(key);
    return found != nullptr && found->type == Type::Bool ? found->boolean : fallback;
  }

  std::size_t length() const {
    return type == Type::Array ? items.size() : fields.size();
  }
};

class JsonParser {
 public:
  explicit JsonParser(const std::string& text) : text_(text) {}

  Json parse() {
    Json value = parse_value();
    skip_space();
    if (pos_ != text_.size()) fail("trailing characters");
    return value;
  }

 private:
  const std::string& text_;
  std::size_t pos_ = 0;

  [[noreturn]] void fail(const std::string& why) const {
    throw std::runtime_error("invalid JSON: " + why + " at byte " + std::to_string(pos_));
  }

  void skip_space() {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c != ' ' && c != '\n' && c != '\r' && c != '\t') break;
      ++pos_;
    }
  }

  char peek() const {
    if (pos_ >= text_.size()) fail("unexpected end");
    return text_[pos_];
  }

  bool consume(char c) {
    skip_space();
    if (pos_ < text_.size() && text_[pos_] == c) {
      ++pos_;
      return true;
    }
    return false;
  }

  void expect(char c) {
    if (!consume(c)) fail(std::string("expected '") + c + "'");
  }

  void literal(const char* word) {
    const std::size_t n = std::strlen(word);
    if (text_.compare(pos_, n, word) != 0) fail(std::string("expected ") + word);
    pos_ += n;
  }

  Json parse_value() {
    skip_space();
    switch (peek()) {
      case '{':
        return parse_object();
      case '[':
        return parse_array();
      case '"': {
        Json value;
        value.type = Json::Type::String;
        value.text = parse_string();
        return value;
      }
      case 't': {
        literal("true");
        Json value;
        value.type = Json::Type::Bool;
        value.boolean = true;
        return value;
      }
      case 'f': {
        literal("false");
        Json value;
        value.type = Json::Type::Bool;
        return value;
      }
      case 'n': {
        literal("null");
        return Json{};
      }
      default:
        return parse_number();
    }
  }

  static void append_utf8(std::string& out, unsigned code) {
    if (code <= 0x7F) {
      out.push_back(static_cast<char>(code));
    } else if (code <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (code >> 6)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (code >> 12)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (code >> 18)));
      out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
  }

  unsigned parse_hex4() {
    if (pos_ + 4 > text_.size()) fail("short \\u escape");
    unsigned value = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = text_[pos_++];
      value <<= 4;
      if (c >= '0' && c <= '9') {
        value |= static_cast<unsigned>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        value |= static_cast<unsigned>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        value |= static_cast<unsigned>(c - 'A' + 10);
      } else {
        fail("bad \\u escape");
      }
    }
    return value;
  }

  std::string parse_string() {
    expect('"');
    std::string out;
    for (;;) {
      if (pos_ >= text_.size()) fail("unterminated string");
      const char c = text_[pos_++];
      if (c == '"') return out;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (pos_ >= text_.size()) fail("unterminated escape");
      const char esc = text_[pos_++];
      switch (esc) {
        case '"':
        case '\\':
        case '/':
          out.push_back(esc);
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'u': {
          unsigned code = parse_hex4();
          if (code >= 0xD800 && code <= 0xDBFF && pos_ + 6 <= text_.size() &&
              text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
            pos_ += 2;
            const unsigned low = parse_hex4();
            if (low >= 0xDC00 && low <= 0xDFFF) {
              code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            }
          }
          append_utf8(out, code);
          break;
        }
        default:
          fail("unknown escape");
      }
    }
  }

  Json parse_number() {
    skip_space();
    const char* begin = text_.c_str() + pos_;
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(begin, &end);
    if (end == begin || errno == ERANGE) fail("bad number");
    pos_ += static_cast<std::size_t>(end - begin);
    Json out;
    out.type = Json::Type::Number;
    out.number = value;
    return out;
  }

  Json parse_array() {
    expect('[');
    Json out;
    out.type = Json::Type::Array;
    if (consume(']')) return out;
    for (;;) {
      out.items.push_back(parse_value());
      if (consume(']')) return out;
      expect(',');
    }
  }

  Json parse_object() {
    expect('{');
    Json out;
    out.type = Json::Type::Object;
    if (consume('}')) return out;
    for (;;) {
      skip_space();
      std::string key = parse_string();
      expect(':');
      out.fields.emplace_back(std::move(key), parse_value());
      if (consume('}')) return out;
      expect(',');
    }
  }
};

std::string json_quote(const std::string& text) {
  std::string out;
  for (unsigned char c : text) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  return out;
}

std::vector<unsigned char> base64_decode(const std::string& in) {
  auto value = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  std::vector<unsigned char> out;
  int buffer = 0;
  int bits = 0;
  for (char c : in) {
    const int v = value(c);
    if (v < 0) continue;
    buffer = (buffer << 6) | v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<unsigned char>((buffer >> bits) & 0xFF));
    }
  }
  return out;
}

// ----------------------------------------------------------------------- HTTP
struct Endpoint {
  std::string host = "127.0.0.1";
  int port = 8730;
};

Endpoint parse_endpoint(std::string url) {
  if (url.rfind("https://", 0) == 0) {
    throw std::runtime_error("https is not supported: the console is a loopback HTTP service");
  }
  if (url.rfind("http://", 0) == 0) url = url.substr(7);
  const std::size_t slash = url.find('/');
  if (slash != std::string::npos) url = url.substr(0, slash);
  if (url.empty()) throw std::runtime_error("empty console URL");

  Endpoint endpoint;
  const std::size_t colon = url.rfind(':');
  if (colon == std::string::npos) {
    endpoint.host = url;
  } else {
    endpoint.host = url.substr(0, colon);
    endpoint.port = std::atoi(url.c_str() + colon + 1);
    if (endpoint.port <= 0 || endpoint.port > 65535) {
      throw std::runtime_error("bad port in the console URL");
    }
  }
  if (endpoint.host.empty()) throw std::runtime_error("empty host in the console URL");
  return endpoint;
}

struct Reply {
  int status = 0;
  std::string body;
};

class Client {
 public:
  Client(Endpoint endpoint, std::string url)
      : endpoint_(std::move(endpoint)), url_(std::move(url)) {}

  const std::string& url() const { return url_; }

  Json get(const std::string& path) const { return call("GET", path, ""); }

  Json post(const std::string& path, const std::string& payload) const {
    return call("POST", path, payload);
  }

 private:
  Json call(const std::string& method, const std::string& path,
            const std::string& payload) const {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    const std::string service = std::to_string(endpoint_.port);
    const int resolved =
        ::getaddrinfo(endpoint_.host.c_str(), service.c_str(), &hints, &addresses);
    if (resolved != 0 || addresses == nullptr) {
      throw std::runtime_error(std::string("cannot resolve ") + endpoint_.host + ": " +
                               ::gai_strerror(resolved));
    }

    int fd = -1;
    std::string last_error;
    for (addrinfo* address = addresses; address != nullptr; address = address->ai_next) {
      fd = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
      if (fd < 0) continue;
      timeval timeout{3, 0};
      ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
      ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
      if (::connect(fd, address->ai_addr, address->ai_addrlen) == 0) break;
      last_error = std::strerror(errno);
      ::close(fd);
      fd = -1;
    }
    ::freeaddrinfo(addresses);
    if (fd < 0) {
      throw std::runtime_error("connect to " + endpoint_.host + ":" + service + " failed: " +
                               (last_error.empty() ? "no route" : last_error));
    }

    std::string request = method + " " + path + " HTTP/1.1\r\n";
    request += "Host: " + endpoint_.host + ":" + service + "\r\n";
    request += "User-Agent: halcyon-gtk/0.1\r\n";
    request += "Accept: application/json\r\n";
    request += "Connection: close\r\n";
    if (method == "POST") {
      request += "Content-Type: application/json\r\n";
      request += "Content-Length: " + std::to_string(payload.size()) + "\r\n";
    }
    request += "\r\n";
    request += payload;

    std::size_t sent = 0;
    while (sent < request.size()) {
      const ssize_t n = ::send(fd, request.data() + sent, request.size() - sent, 0);
      if (n <= 0) {
        ::close(fd);
        throw std::runtime_error("send to the console failed");
      }
      sent += static_cast<std::size_t>(n);
    }

    std::string raw;
    char buffer[4096];
    for (;;) {
      const ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
      if (n == 0) break;
      if (n < 0) {
        if (errno == EINTR) continue;
        ::close(fd);
        throw std::runtime_error("the console did not answer");
      }
      raw.append(buffer, static_cast<std::size_t>(n));
    }
    ::close(fd);

    const std::size_t line_end = raw.find("\r\n");
    if (line_end == std::string::npos) throw std::runtime_error("malformed HTTP reply");
    int status = 0;
    if (std::sscanf(raw.c_str(), "HTTP/%*d.%*d %d", &status) != 1) {
      throw std::runtime_error("malformed HTTP status line");
    }
    const std::size_t head_end = raw.find("\r\n\r\n");
    const std::string body = head_end == std::string::npos ? std::string() : raw.substr(head_end + 4);
    const Json parsed = body.empty() ? Json{} : JsonParser(body).parse();
    if (status != 200) {
      throw std::runtime_error(parsed.get_str("error", "HTTP " + std::to_string(status)));
    }
    return parsed;
  }

  Endpoint endpoint_;
  std::string url_;
};

// ---------------------------------------------------------------------- model
struct Rung {
  int index = 0;
  std::string label;
  double bps = 0.0;
  double thr = 0.0;
};

struct Profile {
  std::string id;
  std::string label;
  std::string band;
  double bw_hz = 0.0;
  std::vector<Rung> modes;
};

std::vector<Profile> profiles_from(const Json& modes) {
  std::vector<Profile> profiles;
  const Json& rows = modes.at("profiles");
  for (std::size_t i = 0; i < rows.length(); ++i) {
    const Json& row = rows.at(i);
    Profile profile;
    profile.id = row.get_str("id");
    profile.label = row.get_str("label", profile.id);
    profile.band = row.get_str("band");
    profile.bw_hz = row.get_num("bw_hz");
    const Json& rungs = row.at("modes");
    for (std::size_t j = 0; j < rungs.length(); ++j) {
      const Json& rung = rungs.at(j);
      profile.modes.push_back(
          Rung{static_cast<int>(rung.get_num("i", static_cast<double>(j))),
               rung.get_str("label", "?"), rung.get_num("bps"),
               rung.get_num("thr")});
    }
    if (!profile.id.empty()) profiles.push_back(std::move(profile));
  }
  return profiles;
}

struct Status {
  Json radio;
  Json services;
  Json cat;
  Json tci;
  std::vector<unsigned char> spectrum;
  std::string error;
};

Status fetch_status(const Client& client) {
  Status status;
  status.radio = client.get("/api/radio");
  try {
    status.services = client.get("/api/services");
  } catch (const std::exception&) {
    status.services = Json{};
  }
  try {
    status.cat = client.get("/api/cat");
  } catch (const std::exception&) {
    status.cat = Json{};
  }
  try {
    status.tci = client.get("/api/tci");
  } catch (const std::exception&) {
    status.tci = Json{};
  }
  if (status.radio.get_bool("connected")) {
    try {
      const Json spectrum = client.get("/api/radio/spectrum");
      const std::string row = spectrum.get_str("row");
      if (!row.empty()) status.spectrum = base64_decode(row);
    } catch (const std::exception&) {
      // The waterfall is a convenience; the status rows are not.
    }
  }
  return status;
}

// ----------------------------------------------------------------------- text
std::string fixed(double value, int precision) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.*f", precision, value);
  return buffer;
}

std::string megahertz(double hz) { return fixed(hz / 1e6, 6) + " MHz"; }

std::string radio_text(const Json& radio) {
  if (!radio.get_bool("connected")) {
    return "radio  not connected -- Discover HL2, or send through the simulated channel";
  }
  std::string line = "radio  " + radio.get_str("board", "HL2") + "  " +
                     megahertz(radio.get_num("freq_hz")) + "  " +
                     std::to_string(std::lround(radio.get_num("rate") / 1000.0)) + " kHz  LNA " +
                     std::to_string(std::lround(radio.get_num("lna_db"))) + " dB  " +
                     (radio.get_bool("ptt") ? "TX" : "rx");
  const std::string mac = radio.get_str("mac");
  if (!mac.empty()) line += "  " + mac;
  return line;
}

std::string host_text(const Json& services) {
  if (services.at("host").get_bool("running")) {
    return "host  running -- PAT/VarAC dial 8300 and 8301";
  }
  return "host  off";
}

std::string rig_text(const Json& cat, const Json& tci) {
  std::string line;
  if (cat.get_bool("connected")) {
    line = "CAT  " + megahertz(cat.get_num("freq_hz")) + "  " + cat.get_str("mode", "?");
    if (cat.get_bool("ptt")) line += "  TX";
    const Json* strength = cat.get("strength");
    if (strength != nullptr && strength->type == Json::Type::Number) {
      line += "  S" + fixed(strength->number, 0);
    }
  } else {
    line = "CAT  no session";
  }
  if (tci.get_bool("connected")) {
    line += "  |  TCI " + megahertz(tci.get_num("vfo_hz")) + " " + tci.get_str("mode");
  }
  return line;
}

std::string mode_text(const std::vector<Profile>& profiles, std::size_t profile, int level) {
  if (profiles.empty()) return "L?";
  const Profile& chosen = profiles[std::min(profile, profiles.size() - 1)];
  if (chosen.modes.empty()) return chosen.label;
  const int index = std::clamp(level, 0, static_cast<int>(chosen.modes.size()) - 1);
  const Rung& rung = chosen.modes[static_cast<std::size_t>(index)];
  return "L" + std::to_string(index + 1) + " " + rung.label + " " + fixed(rung.bps, 0) + " bps";
}

std::string profile_text(const std::vector<Profile>& profiles, std::size_t profile, int level) {
  if (profiles.empty()) return "profile ...";
  const Profile& chosen = profiles[std::min(profile, profiles.size() - 1)];
  const Rung& rung =
      chosen.modes.empty()
          ? Rung{}
          : chosen.modes[static_cast<std::size_t>(
                std::clamp(level, 0, static_cast<int>(chosen.modes.size()) - 1))];
  return chosen.label + "  |  L" +
         std::to_string(chosen.modes.empty()
                            ? 0
                            : std::clamp(level, 0, static_cast<int>(chosen.modes.size()) - 1) + 1) +
         " " + rung.label + " " + fixed(rung.bps, 0) + " bps  |  " + fixed(chosen.bw_hz, 0) +
         " Hz";
}

std::string decoded_line(const Json& reply) {
  const Json& attempts = reply.at("attempts");
  if (attempts.length() == 0) return "rx  no attempt in the reply";
  const Json& first = attempts.at(0);
  if (first.get_bool("ok")) {
    return "rx  " + first.get_str("decoded") + "  [" + fixed(first.get_num("reported_snr"), 1) +
           " dB]";
  }
  return "rx  no copy -- header " + std::string(first.get_bool("header_ok") ? "ok" : "lost") +
         ", " + std::to_string(std::lround(first.get_num("bytes"))) + " bytes";
}

Json post_decode(const Client& client, const std::string& profile, int level,
                 const std::string& text) {
  const std::string body = "{\"profile\":\"" + json_quote(profile) + "\",\"mcs\":" +
                           std::to_string(level) + ",\"text\":\"" + json_quote(text) +
                           "\",\"snr\":9.0,\"channel\":\"awgn\",\"looks\":1}";
  return client.post("/api/decode", body);
}


#include "gtk_window.inc"

// ---------------------------------------------------------------------- entry
int run_check(const Client& client, const std::vector<Profile>& profiles,
              const std::string& send_text) {
  std::cout << "console: " << client.url() << "\n";
  std::cout << "modes: " << profiles.size() << " profiles\n";
  const std::size_t profile = 0;
  const int level = profiles.empty()
                        ? 0
                        : std::min(4, static_cast<int>(profiles.front().modes.size()) - 1);
  std::cout << "profile: " << profile_text(profiles, profile, level) << "\n";

  Status status;
  try {
    status = fetch_status(client);
  } catch (const std::exception& e) {
    std::cerr << "halcyon-gtk: cannot reach the console at " << client.url() << ": " << e.what()
              << "\nstart it with: python -m halcyon.ui --port 8730\n";
    return 1;
  }
  std::cout << radio_text(status.radio) << "\n";
  std::cout << host_text(status.services) << "\n";
  std::cout << rig_text(status.cat, status.tci) << "\n";

  if (!send_text.empty()) {
    const std::string id = profiles.empty() ? std::string("wide") : profiles.front().id;
    std::cout << "tx  " << send_text << "  [" << mode_text(profiles, profile, level) << "]\n";
    try {
      const Json reply = post_decode(client, id, level, send_text);
      std::cout << decoded_line(reply) << "\n";
    } catch (const std::exception& e) {
      std::cerr << "halcyon-gtk: send failed: " << e.what() << "\n";
      return 1;
    }
  }
  return 0;
}

void usage() {
  std::puts(
      "usage: halcyon-gtk [--url http://127.0.0.1:8730] [--check] [--send TEXT]\n"
      "                   [--screenshot FILE]\n"
      "  --url URL        console to attach to (also HALCYON_URL)\n"
      "  --check          print the console state and exit, no window\n"
      "  --send TEXT      send a message and show what it decoded\n"
      "  --screenshot F   draw the window, save it as PNG, then exit\n"
      "\n"
      "Needs GTK 4.  The console must be running:\n"
      "  python -m halcyon.ui --port 8730\n"
      "On a machine with no display, use halcyon-tui; for Qt use halcyon-gui.");
}

gboolean on_tick(gpointer data) {
  static_cast<App*>(data)->tick();
  return G_SOURCE_CONTINUE;
}

gboolean on_screenshot(gpointer data) {
  auto* app = static_cast<App*>(data);
  if (app->take_screenshot(app->screenshot_path())) {
    app->quit();
    return G_SOURCE_REMOVE;
  }
  if (++app->screenshot_tries() < 20) return G_SOURCE_CONTINUE;
  std::cerr << "halcyon-gtk: could not save " << app->screenshot_path() << "\n";
  app->set_exit_code(1);
  app->quit();
  return G_SOURCE_REMOVE;
}

}  // namespace

int main(int argc, char** argv) {
  std::string url = "http://127.0.0.1:8730";
  if (const char* env = std::getenv("HALCYON_URL")) url = env;
  bool check = false;
  std::string send_text;
  std::string screenshot;

  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    auto value = [&](const std::string& what) -> std::string {
      if (i + 1 >= argc) {
        std::cerr << "halcyon-gtk: " << what << " needs a value\n";
        std::exit(2);
      }
      return argv[++i];
    };
    if (argument == "--url") {
      url = value("--url");
    } else if (argument == "--check") {
      check = true;
    } else if (argument == "--send") {
      send_text = value("--send");
    } else if (argument == "--screenshot") {
      screenshot = value("--screenshot");
    } else if (argument == "--help" || argument == "-h") {
      usage();
      return 0;
    } else {
      std::cerr << "halcyon-gtk: unknown option " << argument << "\n";
      usage();
      return 2;
    }
  }

  Client client(parse_endpoint(url), url);
  Json modes;
  std::vector<Profile> profiles;
  try {
    modes = client.get("/api/modes");
    profiles = profiles_from(modes);
  } catch (const std::exception& e) {
    std::cerr << "halcyon-gtk: cannot reach the console at " << url << ": " << e.what() << "\n"
              << "start it with: python -m halcyon.ui --port 8730\n";
    return 1;
  }
  if (profiles.empty()) {
    std::cerr << "halcyon-gtk: the console reported no modes\n";
    return 1;
  }

  if (check) return run_check(client, profiles, send_text);

  if (!gtk_init_check()) {
    std::cerr << "halcyon-gtk: no display available; use halcyon-tui, or --check\n";
    return 1;
  }

  App app(&client, url, profiles);
  app.set_screenshot_path(screenshot);
  app.build_window();
  app.start_poll();
  app.start_actions();
  if (!send_text.empty()) app.send_message(send_text);

  GMainLoop* loop = g_main_loop_new(nullptr, FALSE);
  app.set_loop(loop);
  g_timeout_add(200, on_tick, &app);
  if (!screenshot.empty()) g_timeout_add(1800, on_screenshot, &app);

  gtk_window_present(GTK_WINDOW(app.window()));
  g_main_loop_run(loop);

  app.stop_poll();
  g_main_loop_unref(loop);
  return app.exit_code();
}
