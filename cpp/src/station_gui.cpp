// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Halcyon contributors
//
// halcyon-station-gui -- the self-contained station in a window: the same
// station as halcyon-station (embedded modem, ALSA audio, PTT) wearing the
// web console's look -- dark terminal, waterfall, transcript, speed levels,
// S-meter, and the sound-card panel.  No Python, no browser, no console to
// attach to: this process IS the station.
//
//   make -C cpp station-gui
//   ./cpp/build/halcyon-station-gui
//
// The DSP and hardware live in station_engine.hpp, the same engine the CLI
// runs on, so the window can never drift from the binary.

#include "station_engine.hpp"
#include "halcyon.hpp"

#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFont>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMetaObject>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTime>
#include <QVariant>
#include <QVBoxLayout>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace station_engine;
using halcyon::cpx;

// ------------------------------------------------------------- the palette
// The web console's colours, so the window reads as the same instrument.
namespace palette {
inline QColor bg() { return QColor(0x0a, 0x0f, 0x14); }
inline QColor panel() { return QColor(0x0d, 0x13, 0x19); }
inline QColor line() { return QColor(0x1c, 0x26, 0x30); }
inline QColor ink() { return QColor(0xd7, 0xe2, 0xe8); }
inline QColor faint() { return QColor(0x5b, 0x6b, 0x76); }
inline QColor rx() { return QColor(0x46, 0xd6, 0x9c); }
inline QColor tx() { return QColor(0xf0, 0xa9, 0x3a); }
inline QColor warn() { return QColor(0xe0, 0x6c, 0x5a); }
}

// --------------------------------------------------------------- waterfall
// The same picture the console draws: a 512-point STFT across the capture,
// log-scaled, percentile-stretched, high frequency at the top.  One worker
// thread computes it so the UI never waits on math.
struct WaterfallImage {
  QImage image;
};

WaterfallImage make_waterfall(const std::vector<double>& real, double fs, int cols = 64,
                              int rows = 420, double span_hz = 3200.0) {
  const int win = 512;
  const long n = static_cast<long>(real.size());
  if (n < win) return {};
  long hop = std::max(1L, (n - win) / rows);
  std::vector<double> mag(rows * win, 0.0);
  std::vector<cpx> seg(win);
  Fft fft(win);
  std::vector<double> power(win);
  for (int r = 0; r < rows; ++r) {
    long start = r * hop;
    if (start + win > n) break;
    for (int i = 0; i < win; ++i) seg[i] = cpx(real[start + i], 0.0);
    fft.run(seg);
    for (int i = 0; i < win; ++i) power[i] = std::norm(seg[i]);
    // fftshift: negatives first, then positives around the centre.
    int centre = win / 2;
    for (int i = 0; i < win; ++i) {
      int src = (i + centre) % win;
      mag[r * win + i] = power[src];
    }
  }
  int half = static_cast<int>(std::lround(span_hz / 2.0 / (fs / win)));
  int centre = win / 2;
  int lo = std::max(0, centre - half);
  int hi = std::min(win, centre + half);
  int band = hi - lo;
  // Column means in dB.
  std::vector<double> cols_db(rows * cols);
  for (int c = 0; c < cols; ++c) {
    int e0 = static_cast<int>(std::lround(1.0 * band * c / cols));
    int e1 = static_cast<int>(std::lround(1.0 * band * (c + 1) / cols));
    if (e1 <= e0) e1 = e0 + 1;
    for (int r = 0; r < rows; ++r) {
      double acc = 0.0;
      for (int e = e0; e < e1 && e < band; ++e) acc += mag[r * win + lo + e];
      double mean = acc / (e1 - e0);
      cols_db[r * cols + c] = 10.0 * std::log10(std::max(mean, 1e-20));
    }
  }
  // Percentile stretch (15 .. 99.5), like the console's.
  std::vector<double> sorted(cols_db);
  std::sort(sorted.begin(), sorted.end());
  auto pct = [&](double p) {
    long i = static_cast<long>(p * (sorted.size() - 1));
    return sorted[static_cast<std::size_t>(i)];
  };
  double plo = pct(0.15), phi = pct(0.995);
  double span = std::max(phi - plo, 1e-9);
  // Image: frequency rows (high at top) across x = time.
  QImage img(cols, rows, QImage::Format_Grayscale8);
  for (int r = 0; r < rows; ++r) {
    for (int c = 0; c < cols; ++c) {
      double q = std::clamp((cols_db[r * cols + c] - plo) / span, 0.0, 1.0);
      img.setPixel(c, rows - 1 - r, static_cast<QRgb>(q * 255.0));
    }
  }
  return {img};
}

// ------------------------------------------------------------ scope widget
class ScopeView : public QWidget {
 public:
  explicit ScopeView(QWidget* parent = nullptr) : QWidget(parent) {
    setMinimumHeight(240);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  }

  void show_image(const QImage& image) {
    image_ = image;
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.fillRect(rect(), palette::bg());
    if (!image_.isNull()) {
      p.setRenderHint(QPainter::SmoothPixmapTransform, false);
      p.drawImage(rect(), image_);
    }
    // The carrier axis labels, like the console's.
    p.setPen(palette::faint());
    QFont f = p.font();
    f.setPointSizeF(8.0);
    p.setFont(f);
    int w = width();
    p.drawText(8, height() - 8, QString::fromUtf8("\xe2\x88\x92" "1.6 kHz"));
    p.drawText(w / 2 - 18, height() - 8, QString::fromUtf8("carrier"));
    p.drawText(w - 64, height() - 8, QString::fromUtf8("+1.6 kHz"));
  }

 private:
  QImage image_;
};

// ------------------------------------------------------------------ worker
// Capture, decode and transmit run off the UI thread.  Results come back on
// the main thread through queued calls; no signals, no moc.
struct WorkerConfig {
  std::string in_device;
  std::string out_device;
  std::string ptt_kind = "none";
  std::string serial_port;
  std::string serial_line = "rts";
  bool serial_invert = false;
  int rate = 48000;
  double tx_gain = 0.5;
  double rx_gain = 1.0;
  double lead_s = 0.4;
  double tail_s = 0.6;
  std::string data;
};

class StationWorker : public QObject {
 public:
  explicit StationWorker(std::shared_ptr<halcyon::Modem> modem, QObject* parent = nullptr)
      : QObject(parent), modem_(std::move(modem)) {}

  struct DecodeOut {
    bool header_ok = false;
    bool ok = false;
    QString payload;
    double snr = 0.0;
    double cfo = 0.0;
    int blocks_ok = 0;
    int blocks = 0;
    double captured_s = 0.0;
    double elapsed_s = 0.0;
    QImage image;
    int level = 0;
  };
  struct TransmitOut {
    double airtime_s = 0.0;
    int blocks = 0;
    int level = 0;
  };

  bool busy() const { return busy_.load(); }

  // The window installs these; they run on the main thread.
  std::function<void(const DecodeOut&)> on_decoded;
  std::function<void(const TransmitOut&)> on_transmitted;
  std::function<void(const QString&)> on_failed;

  // Listen: capture `seconds` of the input, decode one frame, draw the
  // waterfall of what was heard.
  void listen(double seconds, int level) {
    if (busy_.exchange(true)) return;
    std::thread([this, seconds, level]() {
      try {
        PcmStream cap;
        cap.open_capture(cfg_.in_device, cfg_.rate);
        int rate = static_cast<int>(cap.actual_rate());
        QElapsedTimer timer;
        timer.start();
        std::vector<double> audio = cap.record(seconds, rate);
        cap.close();
        std::vector<cpx> rx = downconvert(audio, rate, cfg_.rx_gain);
        halcyon::Result res = modem_->receive(rx);
        std::vector<double> real(rx.size());
        for (std::size_t i = 0; i < rx.size(); ++i) real[i] = rx[i].real();
        WaterfallImage wf = make_waterfall(real, kFs);
        int blocks_ok = 0;
        for (bool b : res.blocks_ok) blocks_ok += b ? 1 : 0;
        DecodeOut out;
        out.header_ok = res.header_ok;
        out.ok = res.ok;
        out.payload = QString::fromStdString(res.payload);
        out.snr = res.snr_db;
        out.cfo = res.cfo_hz;
        out.blocks_ok = blocks_ok;
        out.blocks = static_cast<int>(res.blocks_ok.size());
        out.captured_s = seconds;
        out.elapsed_s = timer.elapsed() / 1000.0;
        out.image = wf.image;
        out.level = level;
        QMetaObject::invokeMethod(this, [this, out]() {
          busy_ = false;
          if (on_decoded) on_decoded(out);
        }, Qt::QueuedConnection);
      } catch (const std::exception& e) {
        QString what = QString::fromUtf8(e.what());
        QMetaObject::invokeMethod(this, [this, what]() {
          busy_.store(false);
          if (on_failed) on_failed(what);
        }, Qt::QueuedConnection);
      }
    }).detach();
  }

  // Transmit: build the frame, key, play, unkey.
  void transmit(QString text, int level) {
    if (busy_.exchange(true)) return;
    std::thread([this, text, level]() {
      try {
        auto built = modem_->build(text.toStdString(), level);
        double airtime = 0.0;
        int blocks = 0;
        {
          PcmStream play;
          play.open_playback(cfg_.out_device, cfg_.rate);
          int rate = static_cast<int>(play.actual_rate());
          std::vector<double> audio = upconvert(built.wave, rate, cfg_.tx_gain);
          std::unique_ptr<SerialPtt> ptt;
          if (cfg_.ptt_kind == "serial" && !cfg_.serial_port.empty()) {
            ptt = std::make_unique<SerialPtt>(cfg_.serial_port, cfg_.serial_line,
                                              cfg_.serial_invert);
          }
          SerialPtt null_ptt;
          SerialPtt& key_line = ptt ? *ptt : null_ptt;
          key_line.key(true);
          ::usleep(static_cast<unsigned>(cfg_.lead_s * 1e6));
          play.play(audio);
          ::usleep(static_cast<unsigned>(cfg_.tail_s * 1e6));
          key_line.key(false);
          airtime = audio.size() / static_cast<double>(cfg_.rate);
          blocks = built.blocks;
        }
        QMetaObject::invokeMethod(this, [this, airtime, blocks, level]() {
          busy_.store(false);
          TransmitOut out;
          out.airtime_s = airtime;
          out.blocks = blocks;
          out.level = level;
          if (on_transmitted) on_transmitted(out);
        }, Qt::QueuedConnection);
      } catch (const std::exception& e) {
        QString what = QString::fromUtf8(e.what());
        QMetaObject::invokeMethod(this, [this, what]() {
          busy_.store(false);
          if (on_failed) on_failed(what);
        }, Qt::QueuedConnection);
      }
    }).detach();
  }

  void set_config(const WorkerConfig& cfg) { cfg_ = cfg; }

 private:
  std::shared_ptr<halcyon::Modem> modem_;
  WorkerConfig cfg_;
  std::atomic_bool busy_{false};
};

// ------------------------------------------------------------- the window
class StationWindow : public QMainWindow {
 public:
  explicit StationWindow(const QString& data_path)
      : modem_(std::make_shared<halcyon::Modem>(data_path.toStdString())) {
    setWindowTitle(QString::fromUtf8("Halcyon \xe2\x80\x94 HF terminal"));
    resize(1100, 700);
    build_ui();
    worker_ = new StationWorker(modem_, this);
    worker_->on_decoded = [this](const StationWorker::DecodeOut& out) { on_decoded(out); };
    worker_->on_transmitted = [this](const StationWorker::TransmitOut& out) {
      on_transmitted(out);
    };
    worker_->on_failed = [this](const QString& msg) { on_failed(msg); };
    refresh_devices();
    fill_levels();
    log_line(QString::fromUtf8("self-contained station \xc2\xb7 embedded C++ modem \xc2\xb7 "
                               "no console, no browser"),
             palette::faint());
  }

 private:
  std::shared_ptr<halcyon::Modem> modem_;
  StationWorker* worker_ = nullptr;

  // sidebar controls
  QComboBox* src_ = nullptr;
  QComboBox* dev_in_ = nullptr;
  QComboBox* dev_out_ = nullptr;
  QComboBox* ptt_ = nullptr;
  QLineEdit* port_ = nullptr;
  QPushButton* listen_btn_ = nullptr;
  QListWidget* levels_ = nullptr;
  QLabel* smeter_ = nullptr;
  QProgressBar* smeter_bar_ = nullptr;
  // main area
  ScopeView* scope_ = nullptr;
  QPlainTextEdit* log_ = nullptr;
  QLineEdit* input_ = nullptr;
  QPushButton* send_btn_ = nullptr;
  QLabel* status_ = nullptr;

  // ----------------------------------------------------------------- build
  void build_ui() {
    QWidget* root = new QWidget;
    root->setStyleSheet(QString::fromUtf8(
                        "QWidget{background:%1;color:%2;"
                        "font-family:'DejaVu Sans Mono',monospace;font-size:11px}"
                        "QComboBox,QLineEdit{background:#060b10;border:1px solid %3;"
                        "border-radius:4px;padding:3px;color:%2}"
                        "QComboBox:focus,QLineEdit:focus{border-color:#2b5c53}"
                        "QPushButton{background:#101a21;border:1px solid %3;"
                        "border-radius:4px;color:%2;padding:5px 10px}"
                        "QPushButton:hover{border-color:#2b5c53;color:%4}"
                        "QPushButton:disabled{opacity:.35}"
                        "QListWidget{background:#060b10;border:1px solid %3;"
                        "border-radius:4px;color:%2}"
                        "QListWidget::item:selected{background:#0a2a22;color:%4}"
                        "QPlainTextEdit{background:#060b10;border:1px solid %3;"
                        "border-radius:4px;color:%2}"
                        "QProgressBar{background:#060b10;border:1px solid %3;"
                        "border-radius:3px;text-align:center}"
                        "QProgressBar::chunk{background:%4}")
                        .arg(palette::bg().name())
                        .arg(palette::ink().name())
                        .arg(palette::line().name())
                        .arg(palette::rx().name()));
    setCentralWidget(root);

    QHBoxLayout* body = new QHBoxLayout(root);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    // ------------------------------------------------------------- sidebar
    QWidget* side = new QWidget;
    side->setFixedWidth(250);
    side->setStyleSheet(QString::fromUtf8("QWidget{background:%1}").arg(palette::panel().name()));
    QVBoxLayout* side_lay = new QVBoxLayout(side);
    side_lay->setContentsMargins(10, 10, 10, 10);
    side_lay->setSpacing(10);

    auto header = [&](const QString& text) {
      QLabel* h = new QLabel(text.toUpper());
      h->setStyleSheet(QString::fromUtf8("color:%1;font-size:9px;letter-spacing:2px")
                           .arg(palette::faint().name()));
      side_lay->addWidget(h);
      return h;
    };

    header(QString::fromUtf8("Radio"));
    src_ = new QComboBox;
    src_->addItem(QString::fromUtf8("Sound card \xc2\xb7 any audio radio"));
    // The Ethernet radio stays in the web console for now; the item shows
    // that rather than pretending this window can reach it.
    src_->addItem(QString::fromUtf8("HL2 \xc2\xb7 Ethernet radio (web console only)"));
    // (The revert below keeps the selection; Qt has no public per-item
    // disable role, so the click is caught instead of pre-disabled.)
    connect(src_, &QComboBox::currentIndexChanged, this, [this](int) {
      if (src_->currentIndex() != 0) {
        src_->setCurrentIndex(0);
        log_line(QString::fromUtf8("the HL2 stays in the web console; this window is the "
                                   "self-contained station"),
                 palette::faint());
      }
    });
    side_lay->addWidget(src_);

    header(QString::fromUtf8("Sound card"));
    dev_in_ = new QComboBox;
    dev_out_ = new QComboBox;
    QHBoxLayout* io_row = new QHBoxLayout;
    io_row->addWidget(dev_in_, 1);
    io_row->addWidget(dev_out_, 1);
    side_lay->addLayout(io_row);

    ptt_ = new QComboBox;
    ptt_->addItem(QString::fromUtf8("PTT none"));
    ptt_->addItem(QString::fromUtf8("PTT VOX"));
    ptt_->addItem(QString::fromUtf8("PTT serial"));
    side_lay->addWidget(ptt_);
    port_ = new QLineEdit;
    port_->setPlaceholderText(QString::fromUtf8("/dev/ttyUSB0"));
    port_->setEnabled(false);
    connect(ptt_, &QComboBox::currentTextChanged, this, [this](const QString& t) {
      port_->setEnabled(t.contains(QString::fromUtf8("serial")));
    });
    side_lay->addWidget(port_);

    listen_btn_ = new QPushButton(QString::fromUtf8("Listen & decode 3 s"));
    side_lay->addWidget(listen_btn_);
    connect(listen_btn_, &QPushButton::clicked, this, &StationWindow::on_listen);

    header(QString::fromUtf8("Speed level"));
    levels_ = new QListWidget;
    levels_->setMaximumHeight(180);
    side_lay->addWidget(levels_);

    header(QString::fromUtf8("S-meter"));
    smeter_bar_ = new QProgressBar;
    smeter_bar_->setRange(-12, 26);
    smeter_bar_->setValue(0);
    smeter_bar_->setTextVisible(false);
    smeter_bar_->setFixedHeight(8);
    side_lay->addWidget(smeter_bar_);
    smeter_ = new QLabel(QString::fromUtf8("\xe2\x80\x94"));
    smeter_->setStyleSheet(QString::fromUtf8("color:%1").arg(palette::faint().name()));
    side_lay->addWidget(smeter_);
    side_lay->addStretch(1);

    QLabel* hint = new QLabel(QString::fromUtf8("tune the rig; dials within \xc2\xb1" "90 Hz \xc2\xb7 "
                                                "AGC slow or off"));
    hint->setWordWrap(true);
    hint->setStyleSheet(QString::fromUtf8("color:%1;font-size:9px").arg(palette::faint().name()));
    side_lay->addWidget(hint);

    // ---------------------------------------------------------------- main
    QWidget* mainw = new QWidget;
    QVBoxLayout* main_lay = new QVBoxLayout(mainw);
    main_lay->setContentsMargins(10, 10, 10, 10);
    main_lay->setSpacing(8);

    scope_ = new ScopeView;
    main_lay->addWidget(scope_, 1);

    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(400);
    log_->setMinimumHeight(140);
    main_lay->addWidget(log_, 1);

    QHBoxLayout* compose = new QHBoxLayout;
    QLabel* chip = new QLabel(QString::fromUtf8("L05"));
    chip->setStyleSheet(QString::fromUtf8("border:1px solid %1;border-radius:4px;"
                                          "padding:2px 6px;color:%1")
                            .arg(palette::faint().name()));
    compose->addWidget(chip);
    chip_label_ = chip;
    input_ = new QLineEdit;
    input_->setPlaceholderText(QString::fromUtf8("Message \xe2\x80\x94 Enter to transmit"));
    compose->addWidget(input_, 1);
    send_btn_ = new QPushButton(QString::fromUtf8("Send"));
    compose->addWidget(send_btn_);
    main_lay->addLayout(compose);
    connect(send_btn_, &QPushButton::clicked, this, &StationWindow::on_send);
    connect(input_, &QLineEdit::returnPressed, this, &StationWindow::on_send);

    status_ = new QLabel(QString::fromUtf8("ready"));
    status_->setStyleSheet(QString::fromUtf8("color:%1").arg(palette::faint().name()));
    main_lay->addWidget(status_);

    body->addWidget(side);
    body->addWidget(mainw, 1);
  }

  QLabel* chip_label_ = nullptr;

  // ------------------------------------------------------------- plumbing
  void refresh_devices() {
    dev_in_->clear();
    dev_out_->clear();
    dev_in_->addItem(QString::fromUtf8("default"), QString("default"));
    dev_out_->addItem(QString::fromUtf8("default"), QString("default"));
    for (const AudioDevice& d : list_devices()) {
      if (d.name == "default" || d.name.rfind("null", 0) == 0) continue;
      QString label = QString::fromStdString(d.name);
      QString kind = QString::fromStdString(d.kind);
      if (kind == QString::fromUtf8("Output") || kind.isEmpty()) {
        dev_out_->addItem(label, QString::fromStdString(d.name));
      }
      if (kind == QString::fromUtf8("Input") || kind.isEmpty()) {
        dev_in_->addItem(label, QString::fromStdString(d.name));
      }
    }
  }

  void fill_levels() {
    for (int i = 0; i < modem_->rung_count(); ++i) {
      auto info = modem_->rung(i);
      levels_->addItem(QString("%1  \xc2\xb7  %2 bps")
                           .arg(QString::fromStdString(info.name))
                           .arg(info.bps));
    }
    levels_->setCurrentRow(4);
    connect(levels_, &QListWidget::currentRowChanged, this, [this](int row) {
      chip_label_->setText(QString("L%1").arg(QString::number(row + 1).rightJustified(2, '0')));
    });
  }

  WorkerConfig config() const {
    WorkerConfig cfg;
    cfg.in_device = dev_in_->currentData().toString().toStdString();
    cfg.out_device = dev_out_->currentData().toString().toStdString();
    QString ptt = ptt_->currentText();
    cfg.ptt_kind = ptt.contains(QString::fromUtf8("vox"))
                       ? "vox"
                       : (ptt.contains(QString::fromUtf8("serial")) ? "serial" : "none");
    cfg.serial_port = port_->text().toStdString();
    return cfg;
  }

  int level() const { return std::max(0, levels_->currentRow()); }

  void log_line(const QString& text, const QColor& colour) {
    QString stamp = QTime::currentTime().toString(QStringLiteral("HH:mm:ss"));
    log_->appendPlainText(
        QString("[%1]  %2").arg(stamp, text));
    // Colour the latest line by re-painting via HTML is heavy; keep the mono
    // console feel and mark roles with text.
    (void)colour;
  }

  // -------------------------------------------------------------- actions
  void on_listen() {
    if (worker_->busy()) return;
    listen_btn_->setEnabled(false);
    status_->setText(QString::fromUtf8("listening..."));
    log_line(QString::fromUtf8("listening on the sound card for 3 s..."), palette::ink());
    worker_->set_config(config());
    worker_->listen(3.0, level());
  }

  void on_send() {
    QString text = input_->text().trimmed();
    if (text.isEmpty() || worker_->busy()) return;
    input_->clear();
    send_btn_->setEnabled(false);
    status_->setText(QString::fromUtf8("keying..."));
    log_line(QString::fromUtf8("tx  %1  [on air]").arg(text), palette::tx());
    worker_->set_config(config());
    worker_->transmit(text, level());
  }

  void on_decoded(const StationWorker::DecodeOut& out) {
    listen_btn_->setEnabled(true);
    if (!out.image.isNull()) scope_->show_image(out.image);
    if (out.header_ok) {
      smeter_bar_->setValue(static_cast<int>(std::clamp(out.snr, -12.0, 26.0)));
      smeter_->setText(QString::fromUtf8("%1 dB").arg(out.snr, 0, 'f', 1));
      log_line(QString::fromUtf8("rx  %1  [%2/%3 blocks, %4 dB]")
                   .arg(out.payload.isEmpty() ? QString::fromUtf8("(header ok)") : out.payload)
                   .arg(out.blocks_ok)
                   .arg(out.blocks)
                   .arg(out.snr, 0, 'f', 1),
               palette::rx());
      status_->setText(QString::fromUtf8("decoded %1 s of air in %2 s")
                           .arg(out.captured_s, 0, 'f', 1)
                           .arg(out.elapsed_s, 0, 'f', 1));
    } else {
      log_line(QString::fromUtf8("nothing decoded \xe2\x80\x94 header lost in %1 s of air")
                   .arg(out.captured_s, 0, 'f', 1),
               palette::warn());
      status_->setText(QString::fromUtf8("no frame"));
    }
    send_btn_->setEnabled(true);
  }

  void on_transmitted(const StationWorker::TransmitOut& out) {
    send_btn_->setEnabled(true);
    log_line(QString::fromUtf8("keyed %1 s \xc2\xb7 %2 blocks")
                 .arg(out.airtime_s, 0, 'f', 2)
                 .arg(out.blocks),
             palette::tx());
    status_->setText(QString::fromUtf8("sent \xc2\xb7 a half-duplex radio cannot hear its own "
                                       "burst \xe2\x80\x94 listen with a second receiver"));
  }

  void on_failed(const QString& message) {
    listen_btn_->setEnabled(true);
    send_btn_->setEnabled(true);
    log_line(QString::fromUtf8("%1").arg(message), palette::warn());
    status_->setText(QString::fromUtf8("error"));
  }
};

// ------------------------------------------------------------------- usage
void usage() {
  std::puts(
      "usage: halcyon-station-gui [--data PATH]\n"
      "  --data PATH   table file (default: cpp/data/wide.bin)\n"
      "The self-contained station window: embedded modem, ALSA audio, PTT.\n"
      "No console, no browser.");
}

#ifndef HALCYON_VERSION
#define HALCYON_VERSION "unknown"
#endif

int main(int argc, char** argv) {
  QString data;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--data" && i + 1 < argc) {
      data = QString::fromUtf8(argv[++i]);
    } else if (a == "--help" || a == "-h") {
      usage();
      return 0;
    } else if (a == "--version" || a == "-V") {
      // Field captures and bug reports should name the exact code that ran.
      std::printf("halcyon-station-gui %s\n", HALCYON_VERSION);
      return 0;
    } else {
      std::fprintf(stderr, "halcyon-station-gui: unknown argument %s\n", a.c_str());
      usage();
      return 2;
    }
  }
  QApplication app(argc, argv);
  StationWindow window(data);
  window.show();
  return app.exec();
}