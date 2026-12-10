// --------------------------------------------------------------------- window
//
// The window follows the served station page rather than a generic toolkit
// form: a title bar with the dial and calls, a 292 px sidebar of operator
// panels, the scrolling waterfall and log in the middle, and the status bar.
// The colours and spacing come from the page's stylesheet so the two front
// ends look like the same station.
//
// GTK is a layout toolkit, not a browser: the page's flex/grid rules become
// boxes and grids, and the canvas becomes a GtkDrawingArea.  Everything else
// -- the endpoints, payloads and receiver rules -- is the same.

struct Rgb {
  unsigned char r = 0;
  unsigned char g = 0;
  unsigned char b = 0;
};

Rgb waterfall_colour(unsigned char value) {
  static const double stops[] = {0.00, 0.20, 0.42, 0.66, 0.86, 1.00};
  static const Rgb colours[] = {{4, 8, 14},    {10, 30, 46},   {16, 74, 92},
                                {40, 156, 138}, {150, 226, 160}, {246, 244, 206}};
  const double v = std::clamp(value / 255.0, 0.0, 1.0);
  for (int i = 1; i < 6; ++i) {
    if (v <= stops[i]) {
      const double span = std::max(stops[i] - stops[i - 1], 1e-6);
      const double f = (v - stops[i - 1]) / span;
      return {
          static_cast<unsigned char>(std::lround(colours[i - 1].r +
                                                (colours[i].r - colours[i - 1].r) * f)),
          static_cast<unsigned char>(std::lround(colours[i - 1].g +
                                                (colours[i].g - colours[i - 1].g) * f)),
          static_cast<unsigned char>(std::lround(colours[i - 1].b +
                                                (colours[i].b - colours[i - 1].b) * f)),
      };
    }
  }
  return colours[5];
}

std::string trim_copy(const std::string& text) {
  const std::size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return "";
  const std::size_t last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}

std::string clock_now() {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  char buffer[16];
  std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
  return buffer;
}

std::string db_text(double value) {
  return (value >= 0.0 ? "+" : "") + fixed(value, 1);
}

std::string level_text(int level) {
  char buffer[24];
  std::snprintf(buffer, sizeof(buffer), "L%02d", level + 1);
  return buffer;
}

// ------------------------------------------------------------------ widgets
GtkWidget* mk_box(GtkOrientation orientation, int spacing) {
  return gtk_box_new(orientation, spacing);
}

GtkWidget* mk_label(const std::string& text, const char* css = nullptr, float xalign = 0.0F) {
  GtkWidget* label = gtk_label_new(text.c_str());
  gtk_label_set_xalign(GTK_LABEL(label), xalign);
  if (css != nullptr) gtk_widget_add_css_class(label, css);
  return label;
}

GtkWidget* mk_button(const std::string& text, const char* css = nullptr) {
  GtkWidget* button = gtk_button_new_with_label(text.c_str());
  if (css != nullptr) gtk_widget_add_css_class(button, css);
  return button;
}

GtkWidget* mk_entry(const std::string& text, const char* placeholder = nullptr,
                    const char* css = "input") {
  GtkWidget* entry = gtk_entry_new();
  gtk_editable_set_text(GTK_EDITABLE(entry), text.c_str());
  if (placeholder != nullptr) gtk_entry_set_placeholder_text(GTK_ENTRY(entry), placeholder);
  if (css != nullptr) gtk_widget_add_css_class(entry, css);
  return entry;
}

void box_add(GtkWidget* parent, GtkWidget* child) { gtk_box_append(GTK_BOX(parent), child); }

void grid_add(GtkWidget* grid, GtkWidget* child, int column, int row, int width = 1,
              int height = 1) {
  gtk_grid_attach(GTK_GRID(grid), child, column, row, width, height);
}

std::string widget_text(GtkWidget* widget) {
  const char* text = gtk_editable_get_text(GTK_EDITABLE(widget));
  return text == nullptr ? "" : text;
}

void set_widget_text(GtkWidget* widget, const std::string& text) {
  gtk_editable_set_text(GTK_EDITABLE(widget), text.c_str());
}

void clear_box(GtkWidget* box) {
  GtkWidget* child = gtk_widget_get_first_child(box);
  while (child != nullptr) {
    GtkWidget* next = gtk_widget_get_next_sibling(child);
    gtk_box_remove(GTK_BOX(box), child);
    child = next;
  }
}

// A GtkBox cannot distribute children like the page's flex row, so expandable
// widgets get the flag explicitly.  These little wrappers keep the build code
// readable.
GtkWidget* expand_h(GtkWidget* widget) {
  gtk_widget_set_hexpand(widget, TRUE);
  return widget;
}

// ------------------------------------------------------------------ signals
// Callbacks carry a std::function so panels can be wired with capturing
// lambdas without a static callback per control.
struct SignalBox {
  std::function<void()> fn;
};

void click_trampoline(GtkWidget*, gpointer data) {
  static_cast<SignalBox*>(data)->fn();
}

void changed_trampoline(GtkWidget*, gpointer data) {
  static_cast<SignalBox*>(data)->fn();
}

void notify_trampoline(GObject*, GParamSpec*, gpointer data) {
  static_cast<SignalBox*>(data)->fn();
}

void signal_destroy(gpointer data, GClosure*) { delete static_cast<SignalBox*>(data); }

void on_click(GtkWidget* widget, std::function<void()> fn) {
  g_signal_connect_data(widget, "clicked", G_CALLBACK(click_trampoline),
                        new SignalBox{std::move(fn)}, signal_destroy, G_CONNECT_DEFAULT);
}

void on_changed(GtkWidget* widget, std::function<void()> fn) {
  g_signal_connect_data(widget, "changed", G_CALLBACK(changed_trampoline),
                        new SignalBox{std::move(fn)}, signal_destroy, G_CONNECT_DEFAULT);
}

void on_activate(GtkWidget* widget, std::function<void()> fn) {
  g_signal_connect_data(widget, "activate", G_CALLBACK(changed_trampoline),
                        new SignalBox{std::move(fn)}, signal_destroy, G_CONNECT_DEFAULT);
}

void on_value_changed(GtkWidget* widget, std::function<void()> fn) {
  g_signal_connect_data(widget, "value-changed", G_CALLBACK(changed_trampoline),
                        new SignalBox{std::move(fn)}, signal_destroy, G_CONNECT_DEFAULT);
}

void on_toggled(GtkWidget* widget, std::function<void()> fn) {
  g_signal_connect_data(widget, "toggled", G_CALLBACK(changed_trampoline),
                        new SignalBox{std::move(fn)}, signal_destroy, G_CONNECT_DEFAULT);
}

void on_selected(GtkWidget* widget, std::function<void()> fn) {
  g_signal_connect_data(widget, "notify::selected", G_CALLBACK(notify_trampoline),
                        new SignalBox{std::move(fn)}, signal_destroy, G_CONNECT_DEFAULT);
}

// ------------------------------------------------------------------- canvas
struct ScopeView {
  GtkWidget* area = nullptr;
  std::vector<unsigned char> burst;
  int burst_w = 0;
  int burst_h = 0;
  std::chrono::steady_clock::time_point burst_until{};
  std::vector<unsigned char> live;
  int live_w = 0;
  int live_h = 0;
  bool idle = false;
  std::string hint =
      "no radio connected\n\nDiscover an HL2, or send a message through the simulated channel";
};

void draw_rgb_image(cairo_t* cr, const std::vector<unsigned char>& grey, int w, int h,
                    double x, double y, double target_w, double target_h) {
  if (w <= 0 || h <= 0 ||
      grey.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {
    return;
  }
  std::vector<unsigned char> rgb(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (int row = 0; row < h; ++row) {
    for (int column = 0; column < w; ++column) {
      const Rgb colour = waterfall_colour(grey[static_cast<std::size_t>(row) * w + column]);
      const std::size_t at = (static_cast<std::size_t>(row) * w + column) * 4;
      rgb[at + 0] = colour.b;
      rgb[at + 1] = colour.g;
      rgb[at + 2] = colour.r;
      rgb[at + 3] = 0xFF;
    }
  }
  cairo_surface_t* surface = cairo_image_surface_create_for_data(
      rgb.data(), CAIRO_FORMAT_RGB24, w, h, w * 4);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, target_w / w, target_h / h);
  cairo_set_source_surface(cr, surface, 0, 0);
  cairo_paint(cr);
  cairo_restore(cr);
  cairo_surface_destroy(surface);
}

void draw_scope(GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer data) {
  auto* view = static_cast<ScopeView*>(data);
  cairo_set_source_rgb(cr, 4 / 255.0, 7 / 255.0, 10 / 255.0);
  cairo_paint(cr);

  const bool burst_shown = std::chrono::steady_clock::now() < view->burst_until;
  if (!view->live.empty() && view->live_w > 0 && view->live_h > 0) {
    draw_rgb_image(cr, view->live, view->live_w, view->live_h, 0, 0, width, height);
    if (view->idle) {
      cairo_set_source_rgba(cr, 95 / 255.0, 182 / 255.0, 232 / 255.0, 0.20);
      cairo_set_line_width(cr, 1.0);
      const double centre = std::lround(width / 2.0) + 0.5;
      cairo_move_to(cr, centre, 0);
      cairo_line_to(cr, centre, height);
      cairo_stroke(cr);
    }
  }

  if (burst_shown && !view->burst.empty()) {
    const double strip = std::clamp(height * 0.28, 34.0, 64.0);
    draw_rgb_image(cr, view->burst, view->burst_w, view->burst_h, 0, 0, width, strip);
    cairo_set_source_rgba(cr, 120 / 255.0, 240 / 255.0, 200 / 255.0, 0.35);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 0, strip + 0.5);
    cairo_line_to(cr, width, strip + 0.5);
    cairo_stroke(cr);
  }

  if (view->live.empty() && !burst_shown && !view->hint.empty()) {
    cairo_set_source_rgb(cr, 0.48, 0.55, 0.60);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 13.0);
    std::istringstream lines(view->hint);
    std::string line;
    std::vector<std::string> rows;
    while (std::getline(lines, line)) rows.push_back(line);
    const double line_height = 20.0;
    double y = height / 2.0 - (rows.size() * line_height) / 2.0 + line_height;
    for (const std::string& row : rows) {
      cairo_text_extents_t extents{};
      cairo_text_extents(cr, row.c_str(), &extents);
      cairo_move_to(cr, (width - extents.width) / 2.0, y);
      cairo_show_text(cr, row.c_str());
      y += line_height;
    }
  }

  cairo_set_source_rgb(cr, 25 / 255.0, 36 / 255.0, 48 / 255.0);
  cairo_set_line_width(cr, 1.0);
  cairo_rectangle(cr, 0.5, 0.5, width - 1.0, height - 1.0);
  cairo_stroke(cr);
}

// ---------------------------------------------------------------- s-meter
struct SMeter {
  GtkWidget* area = nullptr;
  double db = 9.0;
};

void draw_meter(GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer data) {
  auto* meter = static_cast<SMeter*>(data);
  cairo_set_source_rgba(cr, 0, 0, 0, 0);
  cairo_paint(cr);
  const int segments = 24;
  const double gap = 2.0;
  const double segment = (width - gap * (segments - 1)) / segments;
  const double frac = std::clamp((meter->db + 12.0) / 38.0, 0.0, 1.0);
  const int lit = static_cast<int>(std::lround(frac * segments));
  const double top = 1.0;
  const double bottom = std::max(1.0, height - 1.0);
  for (int i = 0; i < segments; ++i) {
    const double x = i * (segment + gap);
    if (i < lit) {
      if (i >= 18) {
        cairo_set_source_rgb(cr, 255 / 255.0, 210 / 255.0, 122 / 255.0);
      } else {
        cairo_set_source_rgb(cr, 111 / 255.0, 240 / 255.0, 192 / 255.0);
      }
    } else {
      cairo_set_source_rgb(cr, 22 / 255.0, 32 / 255.0, 42 / 255.0);
    }
    cairo_rectangle(cr, x, top, segment, bottom - top);
    cairo_fill(cr);
  }
}

// --------------------------------------------------------------------- bands
struct Band {
  const char* id;
  const char* label;
  int hz;
};

const Band k_bands[] = {
    {"wide", "2750", 2750},   {"robust", "562", 562},  {"compact", "492", 492},
    {"deep", "375", 375},     {"nano", "234", 234},    {"mini", "225", 225},
    {"micro", "175", 175},
};

// ----------------------------------------------------------------------- css
const char* station_css() {

  return R"CSS(
window { background-color: #05080c; color: #d7e3ee; font-family: Sans; font-size: 13px; }
label { color: #d7e3ee; }
.titlebar { background-image: linear-gradient(to bottom, #0e1721, #080d13); border-bottom: 1px solid #192430; padding: 8px 12px; }
.logo-mark { background-image: linear-gradient(160deg, #1d5a4c, #0d3129); border: 1px solid #2a6f5e; border-radius: 6px; color: #9ff5da; font-size: 15px; min-width: 26px; min-height: 26px; padding: 0; }
.wordmark { color: #d7e3ee; font-size: 12px; font-weight: 600; }
.wordsub { color: #4d5d6b; font-size: 9px; }
.callbar { border-left: 1px solid #192430; padding-left: 9px; margin-left: 3px; }
.tiny { color: #4d5d6b; font-family: monospace; font-size: 8.5px; }
.call-input { background-color: #060b10; border: 1px solid #192430; border-radius: 4px; color: #d7e3ee; font-family: monospace; font-size: 11px; padding: 2px 5px; min-height: 0; min-width: 62px; }
.call-input:focus { border-color: #2b5c53; }
.dial { background-color: #070c11; border: 1px solid #192430; border-radius: 6px; padding: 3px 10px; }
.dial-value { color: #bfe4ff; font-family: monospace; font-size: 13px; }
.dial-unit { color: #4d5d6b; font-family: monospace; font-size: 9.5px; }
.badge { color: #f0a93a; border: 1px solid #3d2f16; background-color: #181206; border-radius: 4px; padding: 3px 7px; font-family: monospace; font-size: 9.5px; }
.badge.on { color: #9ff5da; border-color: #2a6f5e; background-color: #0a2a22; }
.lamp { color: #7c8c9c; font-family: monospace; font-size: 10px; }
.lamp-dot { color: #46d69c; font-size: 12px; }
.lamp-dot.off { color: #3a4653; }
.lamp.tx { color: #f0a93a; }
.lamp.tx .lamp-dot { color: #f0a93a; }
.link-button { color: #7c8c9c; border: 1px solid #192430; border-radius: 5px; padding: 4px 8px; font-size: 11px; }
.link-button:hover { color: #d7e3ee; border-color: #22303d; }

.sidebar { background-color: #0b1118; border-right: 1px solid #192430; }
.panel { border-bottom: 1px solid #192430; background-color: #0b1118; padding: 9px 11px 11px; }
.panel-title { color: #4d5d6b; font-size: 9.5px; font-weight: 600; }
.panel-note { color: #7c8c9c; font-family: monospace; font-size: 9.5px; }
.state { color: #7c8c9c; font-family: monospace; font-size: 9.5px; }
.hint { color: #4d5d6b; font-family: monospace; font-size: 9px; }
.hint.warn { color: #f3c178; }
.hint.bad { color: #ff9d9d; }

.input, entry.input { background-color: #060b10; border: 1px solid #192430; border-radius: 4px; color: #d7e3ee; font-family: monospace; font-size: 10.5px; padding: 3px 6px; min-height: 0; }
.input:focus, entry.input:focus { border-color: #2b5c53; }
spinbutton.input { background-color: #060b10; border: 1px solid #192430; border-radius: 4px; color: #d7e3ee; font-family: monospace; font-size: 10.5px; padding: 0; min-height: 0; }
spinbutton.input entry { background-color: transparent; border: none; color: #d7e3ee; font-family: monospace; font-size: 10.5px; }
spinbutton.input button { background-color: transparent; background-image: none; border: none; color: #7c8c9c; padding: 0 2px; min-height: 0; }

button { background-color: #0a1219; background-image: none; border: 1px solid #192430; border-radius: 4px; color: #7c8c9c; padding: 3px 8px; min-height: 0; font-size: 10.5px; }
button:hover { color: #d7e3ee; border-color: #22303d; }
button.primary { background-image: linear-gradient(to bottom, #175243, #103a31); border-color: #2b5c53; color: #d6fff1; font-weight: 600; }
button.danger { color: #ff9d9d; border-color: #3d2020; }
button.on { background-color: #103a31; background-image: none; border-color: #2b5c53; color: #d6fff1; }
button.wide { padding-left: 10px; padding-right: 10px; }
button:disabled { opacity: 0.4; }
button.band { background-color: #070d13; border: 1px solid #192430; color: #7c8c9c; border-radius: 5px; padding: 5px 0; font-family: monospace; font-size: 10.5px; }
button.band.on { background-color: #122029; border-color: #2b5c53; color: #46d69c; }
button.level-row { background-color: transparent; background-image: none; border: 1px solid transparent; border-radius: 4px; padding: 3px 6px; font-size: 11.5px; }
button.level-row:hover { background-color: #101a23; }
button.level-row.on { background-color: rgba(70,214,156,0.08); border-color: rgba(70,214,156,0.35); }
.level-n { color: #4d5d6b; font-family: monospace; font-size: 9.5px; }
.level-t { color: #d7e3ee; font-size: 11.5px; }
.level-r { color: #7c8c9c; font-family: monospace; font-size: 10px; }
button.level-row.on .level-r { color: #46d69c; }

.check { color: #7c8c9c; font-size: 11px; min-height: 0; }
.check check { background-color: #060b10; background-image: none; border: 1px solid #192430; border-radius: 3px; color: #7c8c9c; box-shadow: none; min-width: 13px; min-height: 13px; }
.check:checked check { background-color: #46d69c; background-image: none; border-color: #46d69c; color: #05080c; box-shadow: none; }

dropdown, dropdown button { background-color: #070d13; border: 1px solid #192430; border-radius: 5px; color: #d7e3ee; font-size: 11px; padding: 3px 6px; min-height: 0; }
dropdown button:hover { border-color: #22303d; }
dropdown button:focus, dropdown button:focus-within, dropdown:focus-within button { background-color: #070d13; border-color: #2b5c53; color: #d7e3ee; outline: none; box-shadow: none; }
dropdown button label { color: #d7e3ee; }
dropdown popover { background-color: #0b1118; border: 1px solid #22303d; color: #d7e3ee; }
/* GTK 4.20+ draws the chosen item by embedding a list row inside the button;
   rows carry the theme's light background, so clear it or the field looks
   like a pale inset on a dark page. */
dropdown row, dropdown row.activatable, dropdown listview row { background-color: transparent; background-image: none; color: #d7e3ee; padding: 0; min-height: 0; border: none; }
dropdown popover row, dropdown popover row.activatable { background-color: transparent; background-image: none; color: #d7e3ee; padding: 2px 7px; min-height: 0; border-radius: 0; }
dropdown popover row.activatable:hover { background-color: #122029; }
dropdown popover row.activatable:selected, dropdown popover row:selected { background-color: #103a31; color: #d6fff1; }

scale trough { background-color: #1c2733; border-radius: 2px; min-height: 3px; }
scale highlight { background-color: #2b5c53; border-radius: 2px; }
scale slider { background-color: #46d69c; border: 2px solid #070c11; border-radius: 50%; min-width: 10px; min-height: 10px; }
.snr-out { color: #d7e3ee; font-family: monospace; font-size: 11px; min-width: 48px; }
.meter { background-color: transparent; }
.meter-cap { color: #4d5d6b; font-family: monospace; font-size: 9px; }
.s-unit { color: #7c8c9c; font-family: monospace; font-size: 9.5px; }
.found { background-color: #0a1219; border: 1px solid #192430; border-radius: 4px; padding: 4px 6px; }
.found:hover { border-color: #2b5c53; }
.found-title { color: #d7e3ee; font-size: 10.5px; font-weight: 600; }
.found-meta { color: #4d5d6b; font-family: monospace; font-size: 9px; }

.scope { background-image: linear-gradient(to bottom, #070c11, #05080c); border-bottom: 1px solid #192430; padding: 8px 10px 6px; }
.axis { color: #4d5d6b; font-family: monospace; font-size: 9px; padding: 4px 2px 0; }
.axis-center { color: #7c8c9c; font-family: monospace; font-size: 9px; }
.log { background-color: #05080c; padding: 12px 14px; }
.msg { background-color: #0a1017; border: 1px solid #192430; border-radius: 7px; padding: 7px 10px; }
.msg.rx { border-left: 2px solid #46d69c; }
.msg.tx { background-color: #12100a; border-right: 2px solid #f0a93a; }
.msg-head { font-family: monospace; font-size: 9px; color: #4d5d6b; }
.msg-dir { font-family: monospace; font-size: 9px; }
.msg-dir.rx { color: #46d69c; }
.msg-dir.tx { color: #f0a93a; }
.msg-meta { font-family: monospace; font-size: 9px; color: #4d5d6b; }
.msg-text { color: #d7e3ee; font-size: 13px; }
.note { color: #4d5d6b; font-family: monospace; font-size: 10px; }
.note.warn { color: #f3c178; }
.note.bad { color: #ff9d9d; }
scrollbar { background-color: transparent; border: none; box-shadow: none; }
scrollbar trough { background-color: transparent; border: none; box-shadow: none; }
scrollbar slider { background-color: #22303d; border: none; border-radius: 4px; min-width: 5px; min-height: 28px; }
scrollbar slider:hover { background-color: #2f4152; }
scrollbar button { background-color: transparent; background-image: none; border: none; box-shadow: none; }
.compose { background-color: #0e1620; border-top: 1px solid #192430; padding: 10px 12px; }
.compose entry { background-color: #060b10; border: 1px solid #22303d; border-radius: 6px; color: #d7e3ee; padding: 8px 10px; font-size: 12.5px; min-height: 0; }
.compose entry:focus { border-color: #2b5c53; }
.compose button { background-image: linear-gradient(to bottom, #175243, #103a31); border-color: #2b5c53; color: #d6fff1; border-radius: 6px; padding: 8px 15px; font-size: 12px; font-weight: 600; }
.compose button:hover { background-image: linear-gradient(to bottom, #1c6453, #12463b); }
.lvchip { color: #7c8c9c; border: 1px solid #192430; border-radius: 4px; padding: 4px 7px; font-family: monospace; font-size: 9.5px; }
.statusbar { background-color: #070c11; border-top: 1px solid #192430; padding: 5px 14px; }
.status-key { color: #4d5d6b; font-family: monospace; font-size: 10px; }
.status-value { color: #7c8c9c; font-family: monospace; font-size: 10px; }
.status-right { color: #4d5d6b; font-family: monospace; font-size: 10px; }
.scroll { border: none; background-color: transparent; }
.scroll viewport { background-color: transparent; }
)CSS";
}

void install_station_css() {
  GtkCssProvider* provider = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
  gtk_css_provider_load_from_string(provider, station_css());
#else
  gtk_css_provider_load_from_data(provider, station_css(), -1);
#endif
  gtk_style_context_add_provider_for_display(gdk_display_get_default(),
                                             GTK_STYLE_PROVIDER(provider),
                                             GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(provider);
}

// ---------------------------------------------------------------------- app
class App {
 public:
  App(Client* client, std::string url, std::vector<Profile> profiles)
      : client_(client), url_(std::move(url)), profiles_(std::move(profiles)) {}

  ~App() {
    stop_poll();
    stop_actions();
  }

  void build_window();
  void start_poll();
  void stop_poll();
  void start_actions();
  void stop_actions();

  void set_loop(GMainLoop* loop) { loop_ = loop; }
  void set_screenshot_path(const std::string& path) { screenshot_path_ = path; }
  const std::string& screenshot_path() const { return screenshot_path_; }
  int& screenshot_tries() { return screenshot_tries_; }
  void set_exit_code(int code) { exit_code_ = code; }
  int exit_code() const { return exit_code_; }
  GtkWidget* window() const { return window_; }

  void send_message(const std::string& text);
  void refresh_now();
  void tick();
  bool take_screenshot(const std::string& path);
  void quit();

 private:
  // ------------------------------------------------------------------ build
  GtkWidget* build_title();
  GtkWidget* build_sidebar();
  GtkWidget* build_main();
  GtkWidget* build_statusbar();
  GtkWidget* make_panel(const std::string& title, GtkWidget** note, const char* css = "panel");
  GtkWidget* label_value(const std::string& key, GtkWidget** value);
  void build_radio_panel(GtkWidget* parent);
  void build_services_panel(GtkWidget* parent);
  void build_cat_panel(GtkWidget* parent);
  void build_bandwidth_panel(GtkWidget* parent);
  void build_levels_panel(GtkWidget* parent);
  void build_propagation_panel(GtkWidget* parent);
  void build_meter_panel(GtkWidget* parent);

  // ------------------------------------------------------------------ state
  const Profile* current_profile() const;
  const Rung* current_mode() const;
  int mode_index() const;
  void pick_auto(bool force);
  void render_bands();
  void render_levels();
  void render_radio();
  void render_services();
  void render_cat();
  void render_tci();
  void sync_status();
  void set_lamp(const std::string& state);
  void set_busy(bool busy);
  void set_meter(double db);
  void render_scope_hint();

  // ------------------------------------------------------------------- text
  void append_message(const std::string& direction, const std::string& text,
                      const std::string& meta);
  void append_note(const std::string& text, const char* kind = nullptr);
  void log_to_end();

  // ---------------------------------------------------------------- actions
  void discover_radio();
  void connect_radio(const Json* found);
  void disconnect_radio();
  void push_radio_settings();
  void toggle_radio_ptt();
  void radio_listen();
  void radio_transmit(const std::string& text);
  void toggle_services();
  void host_command(const std::string& line, const std::string& note);
  void connect_link();
  void abort_link();
  void toggle_tci();
  void tci_ptt();
  void load_rigs(const std::string& query);
  void toggle_cat();
  void cat_apply();
  void cat_ptt();
  void cat_command();
  void apply_bandwidth(int hz);

  // ---------------------------------------------------------------- threads
  void queue(std::function<void()> task);
  void action_loop();
  void ui(std::function<void()> task);
  void poll_loop();
  void render(const Status& status);
  void push_spectrum(const std::vector<unsigned char>& row);
  void scroll_scope(const std::vector<unsigned char>& row, bool idle);
  void idle_row();
  void take_burst(const Json& waterfall);

  Client* client_;
  std::string url_;
  std::vector<Profile> profiles_;

  // title
  GtkWidget* window_ = nullptr;
  GtkWidget* mycall_ = nullptr;
  GtkWidget* to_call_ = nullptr;
  GtkWidget* connect_button_ = nullptr;
  GtkWidget* abort_button_ = nullptr;
  GtkWidget* dial_value_ = nullptr;
  GtkWidget* badge_ = nullptr;
  GtkWidget* lamp_ = nullptr;
  GtkWidget* lamp_dot_ = nullptr;
  GtkWidget* lamp_text_ = nullptr;

  // radio panel
  GtkWidget* rad_led_ = nullptr;
  GtkWidget* rad_state_ = nullptr;
  GtkWidget* rad_ip_ = nullptr;
  GtkWidget* rad_list_ = nullptr;
  GtkWidget* rad_freq_ = nullptr;
  GtkWidget* rad_rate_ = nullptr;
  GtkWidget* rad_lna_ = nullptr;
  GtkWidget* rad_drive_ = nullptr;
  GtkWidget* rad_connect_ = nullptr;
  GtkWidget* rad_ptt_ = nullptr;
  GtkWidget* rad_listen_ = nullptr;
  GtkWidget* rad_sim_ = nullptr;
  GtkWidget* rad_air_ = nullptr;

  // services / tci
  GtkWidget* svc_start_ = nullptr;
  GtkWidget* svc_note_ = nullptr;
  GtkWidget* svc_state_ = nullptr;
  GtkWidget* svc_log_ = nullptr;
  GtkWidget* tci_url_ = nullptr;
  GtkWidget* tci_connect_ = nullptr;
  GtkWidget* tci_ptt_ = nullptr;
  GtkWidget* tci_state_ = nullptr;

  // cat
  GtkWidget* cat_query_ = nullptr;
  GtkWidget* cat_model_ = nullptr;
  GtkWidget* cat_device_ = nullptr;
  GtkWidget* cat_baud_ = nullptr;
  GtkWidget* cat_manage_ = nullptr;
  GtkWidget* cat_host_ = nullptr;
  GtkWidget* cat_connect_ = nullptr;
  GtkWidget* cat_ptt_ = nullptr;
  GtkWidget* cat_freq_ = nullptr;
  GtkWidget* cat_mode_ = nullptr;
  GtkWidget* cat_apply_ = nullptr;
  GtkWidget* cat_raw_ = nullptr;
  GtkWidget* cat_send_ = nullptr;
  GtkWidget* cat_state_ = nullptr;
  GtkWidget* cat_note_ = nullptr;

  // bandwidth / levels / propagation / meter
  GtkWidget* bw_box_ = nullptr;
  GtkWidget* bw_note_ = nullptr;
  GtkWidget* levels_box_ = nullptr;
  GtkWidget* lvl_note_ = nullptr;
  GtkWidget* auto_check_ = nullptr;
  GtkWidget* snr_scale_ = nullptr;
  GtkWidget* snr_output_ = nullptr;
  GtkWidget* path_dd_ = nullptr;
  GtkWidget* qsb_check_ = nullptr;
  GtkWidget* path_note_ = nullptr;
  GtkWidget* meter_caption_ = nullptr;
  GtkWidget* s_unit_ = nullptr;
  SMeter meter_;

  // centre
  ScopeView scope_;
  GtkWidget* log_box_ = nullptr;
  GtkWidget* log_scroll_ = nullptr;
  GtkWidget* level_chip_ = nullptr;
  GtkWidget* message_ = nullptr;
  GtkWidget* send_button_ = nullptr;

  // status
  GtkWidget* st_level_ = nullptr;
  GtkWidget* st_mode_ = nullptr;
  GtkWidget* st_rate_ = nullptr;
  GtkWidget* st_snr_ = nullptr;
  GtkWidget* st_burst_ = nullptr;
  GtkWidget* st_air_ = nullptr;
  GtkWidget* right_note_ = nullptr;
  GtkWidget* footer_ = nullptr;

  std::vector<GtkWidget*> band_buttons_;
  std::vector<Json> rigs_;
  std::vector<int> rig_models_;

  // station state
  std::string profile_ = "wide";
  int level_ = 4;
  double snr_ = 9.0;
  bool qsb_ = true;
  bool auto_ = true;
  std::string path_ = "awgn";
  bool have_last_ = false;
  double last_db_ = 0.0;
  bool busy_ = false;
  bool radio_air_ = false;
  bool radio_connected_ = false;
  Json radio_info_;
  Json host_info_;
  Json tci_info_;
  Json cat_info_;
  bool updating_ = false;
  guint cat_search_source_ = 0;
  int path_index_ = 0;
  int rate_index_ = 0;

  Status last_;
  Status snapshot_;
  std::mutex state_mutex_;
  std::condition_variable wake_cv_;
  bool has_snapshot_ = false;
  bool wake_ = false;
  std::atomic<bool> stop_{false};
  std::thread poll_thread_;

  std::mutex action_mutex_;
  std::condition_variable action_cv_;
  std::deque<std::function<void()>> actions_;
  std::atomic<bool> actions_stop_{false};
  std::thread action_thread_;

  GMainLoop* loop_ = nullptr;
  std::string screenshot_path_;
  int screenshot_tries_ = 0;
  int exit_code_ = 0;
};

// ------------------------------------------------------------------- build
void App::build_window() {
  install_station_css();

  window_ = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(window_), "Halcyon — HF terminal");
  gtk_window_set_default_size(GTK_WINDOW(window_), 1280, 820);
  g_signal_connect(window_, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer data) {
                     static_cast<App*>(data)->quit();
                     return FALSE;
                   }),
                   this);

  GtkWidget* root = mk_box(GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child(GTK_WINDOW(window_), root);

  box_add(root, build_title());

  GtkWidget* body = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_vexpand(body, TRUE);
  box_add(root, body);

  GtkWidget* sidebar_scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sidebar_scroll), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  // The panels ask for the width of their longest row (the CAT list embeds a
  // 46-character rig name); the page keeps the rail at a fixed 292 px and lets
  // rows clip, so the scrolled window must not forward that natural width.
  gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sidebar_scroll), FALSE);
  gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(sidebar_scroll), FALSE);
  gtk_widget_add_css_class(sidebar_scroll, "scroll");
  gtk_widget_set_hexpand(sidebar_scroll, FALSE);
  gtk_widget_set_size_request(sidebar_scroll, 300, -1);
  gtk_widget_set_vexpand(sidebar_scroll, TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sidebar_scroll), build_sidebar());
  box_add(body, sidebar_scroll);

  GtkWidget* main = build_main();
  gtk_widget_set_hexpand(main, TRUE);
  gtk_widget_set_vexpand(main, TRUE);
  box_add(body, main);

  box_add(root, build_statusbar());

  append_note("link established · audio path is simulated, nothing is transmitted on air");
  render_bands();
  pick_auto(true);
  render_levels();
  sync_status();
  render_radio();
  render_services();
  render_cat();
  render_tci();
  load_rigs("dummy");
  g_timeout_add(
      90,
      +[](gpointer data) -> gboolean {
        static_cast<App*>(data)->idle_row();
        return G_SOURCE_CONTINUE;
      },
      this);
}

GtkWidget* App::build_title() {
  GtkWidget* title = mk_box(GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_add_css_class(title, "titlebar");

  GtkWidget* mark = mk_label("◈", "logo-mark", 0.5F);
  gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
  box_add(title, mark);

  GtkWidget* words = mk_box(GTK_ORIENTATION_VERTICAL, 0);
  box_add(words, mk_label("HALCYON", "wordmark"));
  box_add(words, mk_label("HF DATA TERMINAL", "wordsub"));
  box_add(title, words);

  GtkWidget* callbar = mk_box(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class(callbar, "callbar");
  GtkWidget* my = mk_box(GTK_ORIENTATION_VERTICAL, 1);
  box_add(my, mk_label("MYCALL", "tiny"));
  mycall_ = mk_entry("N0CALL", nullptr, "call-input");
  gtk_editable_set_width_chars(GTK_EDITABLE(mycall_), 7);
  gtk_editable_set_max_width_chars(GTK_EDITABLE(mycall_), 7);
  box_add(my, mycall_);
  box_add(callbar, my);
  GtkWidget* to = mk_box(GTK_ORIENTATION_VERTICAL, 1);
  box_add(to, mk_label("TO", "tiny"));
  to_call_ = mk_entry("", "—", "call-input");
  gtk_editable_set_width_chars(GTK_EDITABLE(to_call_), 7);
  gtk_editable_set_max_width_chars(GTK_EDITABLE(to_call_), 7);
  box_add(to, to_call_);
  box_add(callbar, to);
  connect_button_ = mk_button("CONNECT", "primary");
  on_click(connect_button_, [this]() { connect_link(); });
  box_add(callbar, connect_button_);
  abort_button_ = mk_button("ABORT", "danger");
  on_click(abort_button_, [this]() { abort_link(); });
  box_add(callbar, abort_button_);
  box_add(title, callbar);

  GtkWidget* dial = mk_box(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class(dial, "dial");
  dial_value_ = mk_label("14.105.000", "dial-value");
  box_add(dial, dial_value_);
  box_add(dial, mk_label("MHz USB", "dial-unit"));
  box_add(title, dial);

  GtkWidget* spacer = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  box_add(title, spacer);

  badge_ = mk_label("SIMULATED IONOSPHERE", "badge");
  box_add(title, badge_);

  lamp_ = mk_box(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class(lamp_, "lamp");
  lamp_dot_ = mk_label("●", "lamp-dot");
  lamp_text_ = mk_label("READY", nullptr);
  gtk_widget_add_css_class(lamp_text_, "status-value");
  box_add(lamp_, lamp_dot_);
  box_add(lamp_, lamp_text_);
  box_add(title, lamp_);

  GtkWidget* lab = mk_button("lab console →", "link-button");
  on_click(lab, [this]() {
    const std::string uri = url_ + "/console";
#if GTK_CHECK_VERSION(4, 10, 0)
    GtkUriLauncher* launcher = gtk_uri_launcher_new(uri.c_str());
    gtk_uri_launcher_launch(launcher, GTK_WINDOW(window_), nullptr, nullptr, nullptr);
    g_object_unref(launcher);
#else
    gtk_show_uri(GTK_WINDOW(window_), uri.c_str(), GDK_CURRENT_TIME);
#endif
  });
  box_add(title, lab);

  return title;
}

GtkWidget* App::make_panel(const std::string& title, GtkWidget** note, const char* css) {
  GtkWidget* panel = mk_box(GTK_ORIENTATION_VERTICAL, 5);
  gtk_widget_add_css_class(panel, css);
  GtkWidget* head = mk_box(GTK_ORIENTATION_HORIZONTAL, 6);
  box_add(head, mk_label(title, "panel-title"));
  GtkWidget* spacer = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  box_add(head, spacer);
  if (note != nullptr) {
    *note = mk_label("", "panel-note", 1.0F);
    box_add(head, *note);
  }
  box_add(panel, head);
  return panel;
}

GtkWidget* App::label_value(const std::string& key, GtkWidget** value) {
  GtkWidget* cell = mk_box(GTK_ORIENTATION_HORIZONTAL, 5);
  box_add(cell, mk_label(key, "status-key"));
  *value = mk_label("—", "status-value");
  box_add(cell, *value);
  return cell;
}

GtkWidget* mk_dropdown(const std::vector<std::string>& items, int selected = 0) {
  const char* const empty[] = {nullptr};
  GtkWidget* dropdown = gtk_drop_down_new_from_strings(empty);
  GtkStringList* list = gtk_string_list_new(nullptr);
  for (const std::string& item : items) gtk_string_list_append(list, item.c_str());
  gtk_drop_down_set_model(GTK_DROP_DOWN(dropdown), G_LIST_MODEL(list));
  g_object_unref(list);
  if (!items.empty()) {
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown),
                               static_cast<guint>(std::clamp(selected, 0,
                                                             static_cast<int>(items.size()) - 1)));
  }
  gtk_widget_add_css_class(dropdown, "select");
  return dropdown;
}

GtkWidget* App::build_sidebar() {
  GtkWidget* sidebar = mk_box(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class(sidebar, "sidebar");
  build_radio_panel(sidebar);
  build_services_panel(sidebar);
  build_cat_panel(sidebar);
  build_bandwidth_panel(sidebar);
  build_levels_panel(sidebar);
  build_propagation_panel(sidebar);
  build_meter_panel(sidebar);
  return sidebar;
}

void App::build_radio_panel(GtkWidget* parent) {
  GtkWidget* note = nullptr;
  GtkWidget* panel = make_panel("Radio", &note);
  rad_led_ = note;
  gtk_widget_remove_css_class(rad_led_, "panel-note");
  gtk_widget_add_css_class(rad_led_, "lamp-dot");
  gtk_widget_add_css_class(rad_led_, "off");
  gtk_label_set_text(GTK_LABEL(rad_led_), "●");
  gtk_label_set_xalign(GTK_LABEL(rad_led_), 1.0F);

  rad_state_ = mk_label("no radio — broadcast a discovery or type an address", "state");
  gtk_label_set_wrap(GTK_LABEL(rad_state_), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(rad_state_), PANGO_WRAP_WORD_CHAR);
  box_add(panel, rad_state_);

  GtkWidget* find_row = mk_box(GTK_ORIENTATION_HORIZONTAL, 4);
  rad_ip_ = expand_h(mk_entry("192.168.1.40"));
  box_add(find_row, rad_ip_);
  GtkWidget* find = mk_button("Find");
  on_click(find, [this]() { discover_radio(); });
  box_add(find_row, find);
  box_add(panel, find_row);

  rad_list_ = mk_box(GTK_ORIENTATION_VERTICAL, 4);
  box_add(panel, rad_list_);

  GtkWidget* grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 3);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
  gtk_widget_set_margin_top(grid, 6);
  auto grid_label = [](const char* text) { return mk_label(text, "tiny"); };

  grid_add(grid, grid_label("MHz"), 0, 0);
  rad_freq_ = expand_h(mk_entry("14.105000"));
  grid_add(grid, rad_freq_, 1, 0);
  grid_add(grid, grid_label("Rate"), 0, 1);
  rad_rate_ = mk_dropdown({"48 kHz", "96 kHz", "192 kHz"}, 0);
  gtk_widget_set_hexpand(rad_rate_, TRUE);
  grid_add(grid, rad_rate_, 1, 1);
  grid_add(grid, grid_label("LNA"), 0, 2);
  rad_lna_ = gtk_spin_button_new_with_range(-12, 48, 1);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(rad_lna_), 16);
  gtk_widget_add_css_class(rad_lna_, "input");
  gtk_widget_set_hexpand(rad_lna_, TRUE);
  grid_add(grid, rad_lna_, 1, 2);
  grid_add(grid, grid_label("Drive"), 0, 3);
  rad_drive_ = gtk_spin_button_new_with_range(0, 15, 1);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(rad_drive_), 8);
  gtk_widget_add_css_class(rad_drive_, "input");
  gtk_widget_set_hexpand(rad_drive_, TRUE);
  grid_add(grid, rad_drive_, 1, 3);
  box_add(panel, grid);

  on_value_changed(rad_lna_, [this]() { push_radio_settings(); });
  on_value_changed(rad_drive_, [this]() { push_radio_settings(); });
  on_activate(rad_freq_, [this]() { push_radio_settings(); });
  on_selected(rad_rate_, [this]() { push_radio_settings(); });

  GtkWidget* connect_row = mk_box(GTK_ORIENTATION_HORIZONTAL, 4);
  rad_connect_ = mk_button("Connect");
  gtk_widget_set_hexpand(rad_connect_, TRUE);
  on_click(rad_connect_, [this]() {
    if (radio_connected_) {
      disconnect_radio();
    } else {
      connect_radio(nullptr);
    }
  });
  box_add(connect_row, rad_connect_);
  rad_ptt_ = mk_button("PTT");
  on_click(rad_ptt_, [this]() { toggle_radio_ptt(); });
  box_add(connect_row, rad_ptt_);
  box_add(panel, connect_row);

  rad_listen_ = mk_button("Listen & decode 3 s");
  gtk_widget_set_hexpand(rad_listen_, TRUE);
  on_click(rad_listen_, [this]() { radio_listen(); });
  box_add(panel, rad_listen_);

  GtkWidget* modes = mk_box(GTK_ORIENTATION_HORIZONTAL, 4);
  rad_sim_ = mk_button("Simulated", "on");
  rad_air_ = mk_button("On air");
  gtk_widget_set_hexpand(rad_sim_, TRUE);
  gtk_widget_set_hexpand(rad_air_, TRUE);
  on_click(rad_sim_, [this]() {
    radio_air_ = false;
    render_radio();
    append_note("sending is decoded through the simulated channel again");
  });
  on_click(rad_air_, [this]() {
    if (!radio_connected_) return;
    radio_air_ = true;
    render_radio();
    append_note("sending goes on air through the radio");
  });
  box_add(modes, rad_sim_);
  box_add(modes, rad_air_);
  box_add(panel, modes);
  box_add(panel, mk_label("Hermes Lite 2 · HPSDR protocol 1 · UDP 1024", "hint"));
  box_add(parent, panel);
}

void App::build_services_panel(GtkWidget* parent) {
  GtkWidget* panel = make_panel("Services", &svc_note_);
  svc_start_ = mk_button("Start modem host");
  gtk_widget_set_hexpand(svc_start_, TRUE);
  on_click(svc_start_, [this]() { toggle_services(); });
  box_add(panel, svc_start_);

  svc_state_ = mk_label("modem host off — PAT and VarAC have nothing to attach to", "state");
  gtk_label_set_wrap(GTK_LABEL(svc_state_), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(svc_state_), PANGO_WRAP_WORD_CHAR);
  box_add(panel, svc_state_);

  GtkWidget* bwrow = mk_box(GTK_ORIENTATION_HORIZONTAL, 4);
  for (const auto& entry : {std::pair<const char*, int>{"BW500", 500},
                            {"BW2300", 2300}, {"BW2750", 2750}}) {
    GtkWidget* button = mk_button(entry.first, "band");
    gtk_widget_set_hexpand(button, TRUE);
    const int hz = entry.second;
    on_click(button, [this, hz]() { apply_bandwidth(hz); });
    box_add(bwrow, button);
  }
  box_add(panel, bwrow);

  svc_log_ = mk_label("", "state");
  gtk_label_set_wrap(GTK_LABEL(svc_log_), TRUE);
  gtk_label_set_lines(GTK_LABEL(svc_log_), 4);
  gtk_label_set_ellipsize(GTK_LABEL(svc_log_), PANGO_ELLIPSIZE_END);
  box_add(panel, svc_log_);
  box_add(panel, mk_label("PAT: pat connect varahf:///CALL\nVarAC: modem localhost:8300",
                          "hint"));

  GtkWidget* tci_grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(tci_grid), 6);
  gtk_grid_set_row_spacing(GTK_GRID(tci_grid), 3);
  gtk_widget_set_margin_top(tci_grid, 4);
  grid_add(tci_grid, mk_label("TCI", "tiny"), 0, 0);
  tci_url_ = expand_h(mk_entry("ws://127.0.0.1:50001"));
  grid_add(tci_grid, tci_url_, 1, 0);
  box_add(panel, tci_grid);

  GtkWidget* tci_row = mk_box(GTK_ORIENTATION_HORIZONTAL, 4);
  tci_connect_ = mk_button("Connect TCI");
  gtk_widget_set_hexpand(tci_connect_, TRUE);
  on_click(tci_connect_, [this]() { toggle_tci(); });
  box_add(tci_row, tci_connect_);
  tci_ptt_ = mk_button("PTT");
  on_click(tci_ptt_, [this]() { tci_ptt(); });
  box_add(tci_row, tci_ptt_);
  box_add(panel, tci_row);

  tci_state_ = mk_label("no TCI session", "state");
  gtk_label_set_wrap(GTK_LABEL(tci_state_), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(tci_state_), PANGO_WRAP_WORD_CHAR);
  box_add(panel, tci_state_);
  box_add(parent, panel);
}

void App::build_cat_panel(GtkWidget* parent) {
  GtkWidget* panel = make_panel("CAT", &cat_note_);
  gtk_label_set_text(GTK_LABEL(cat_note_), "hamlib");

  GtkWidget* query_grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(query_grid), 6);
  grid_add(query_grid, mk_label("Rig", "tiny"), 0, 0);
  cat_query_ = expand_h(mk_entry("", "search 320 rigs"));
  grid_add(query_grid, cat_query_, 1, 0);
  box_add(panel, query_grid);

  cat_model_ = mk_dropdown({}, 0);
  gtk_widget_set_hexpand(cat_model_, TRUE);
  box_add(panel, cat_model_);

  GtkWidget* port_grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(port_grid), 6);
  gtk_grid_set_row_spacing(GTK_GRID(port_grid), 3);
  grid_add(port_grid, mk_label("Port", "tiny"), 0, 0);
  cat_device_ = expand_h(mk_entry("", "/dev/ttyUSB0"));
  grid_add(port_grid, cat_device_, 1, 0);
  grid_add(port_grid, mk_label("Baud", "tiny"), 0, 1);
  cat_baud_ = mk_dropdown({"4800", "9600", "19200", "38400", "57600", "115200"}, 2);
  gtk_widget_set_hexpand(cat_baud_, TRUE);
  grid_add(port_grid, cat_baud_, 1, 1);
  box_add(panel, port_grid);

  cat_manage_ = gtk_check_button_new_with_label("start rigctld for me");
  gtk_check_button_set_active(GTK_CHECK_BUTTON(cat_manage_), TRUE);
  gtk_widget_add_css_class(cat_manage_, "check");
  box_add(panel, cat_manage_);

  GtkWidget* host_grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(host_grid), 6);
  grid_add(host_grid, mk_label("Host", "tiny"), 0, 0);
  cat_host_ = expand_h(mk_entry("127.0.0.1:4532"));
  grid_add(host_grid, cat_host_, 1, 0);
  box_add(panel, host_grid);

  GtkWidget* cat_buttons = mk_box(GTK_ORIENTATION_HORIZONTAL, 4);
  cat_connect_ = mk_button("Connect CAT");
  gtk_widget_set_hexpand(cat_connect_, TRUE);
  on_click(cat_connect_, [this]() {
    if (cat_info_.get_bool("connected")) {
      queue([this]() {
        try {
          client_->post("/api/cat/disconnect", "{}");
          ui([this]() {
            cat_info_ = Json{};
            append_note("CAT session closed; the serial port is free");
            render_cat();
          });
        } catch (const std::exception& e) {
          ui([this, message = std::string(e.what())]() { append_note("cat: " + message, "bad"); });
        }
      });
    } else {
      toggle_cat();
    }
  });
  box_add(cat_buttons, cat_connect_);
  cat_ptt_ = mk_button("PTT");
  on_click(cat_ptt_, [this]() { cat_ptt(); });
  box_add(cat_buttons, cat_ptt_);
  box_add(panel, cat_buttons);

  GtkWidget* tune_grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(tune_grid), 6);
  gtk_grid_set_row_spacing(GTK_GRID(tune_grid), 3);
  grid_add(tune_grid, mk_label("MHz", "tiny"), 0, 0);
  cat_freq_ = expand_h(mk_entry("14.074000"));
  grid_add(tune_grid, cat_freq_, 1, 0);
  grid_add(tune_grid, mk_label("Mode", "tiny"), 0, 1);
  cat_mode_ = mk_dropdown({"USB", "LSB", "CWU", "CWL", "AM", "FM", "DIGU", "DIGL"}, 0);
  gtk_widget_set_hexpand(cat_mode_, TRUE);
  grid_add(tune_grid, cat_mode_, 1, 1);
  box_add(panel, tune_grid);

  cat_apply_ = mk_button("Set VFO & mode");
  gtk_widget_set_hexpand(cat_apply_, TRUE);
  on_click(cat_apply_, [this]() { cat_apply(); });
  box_add(panel, cat_apply_);

  GtkWidget* raw_grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(raw_grid), 6);
  grid_add(raw_grid, mk_label("Raw", "tiny"), 0, 0);
  cat_raw_ = expand_h(mk_entry("", "S 1 VFOB · J 150 · L AF 0.4"));
  grid_add(raw_grid, cat_raw_, 1, 0);
  box_add(panel, raw_grid);

  cat_send_ = mk_button("Send rigctld command");
  gtk_widget_set_hexpand(cat_send_, TRUE);
  on_click(cat_send_, [this]() { cat_command(); });
  box_add(panel, cat_send_);

  cat_state_ = mk_label("no CAT session", "state");
  gtk_label_set_wrap(GTK_LABEL(cat_state_), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(cat_state_), PANGO_WRAP_WORD_CHAR);
  box_add(panel, cat_state_);

  on_changed(cat_query_, [this]() {
    if (cat_search_source_ != 0) {
      g_source_remove(cat_search_source_);
      cat_search_source_ = 0;
    }
    cat_search_source_ = g_timeout_add(
        250,
        +[](gpointer data) -> gboolean {
          auto* app = static_cast<App*>(data);
          app->cat_search_source_ = 0;
          app->load_rigs(widget_text(app->cat_query_));
          return G_SOURCE_REMOVE;
        },
        this);
  });

  box_add(parent, panel);
}

void App::build_bandwidth_panel(GtkWidget* parent) {
  GtkWidget* panel = make_panel("Bandwidth", &bw_note_);
  bw_box_ = mk_box(GTK_ORIENTATION_HORIZONTAL, 4);
  for (const Band& band : k_bands) {
    GtkWidget* button = mk_button(band.label, "band");
    gtk_widget_set_hexpand(button, TRUE);
    const std::string id = band.id;
    on_click(button, [this, id]() {
      profile_ = id;
      pick_auto(true);
      render_bands();
      render_levels();
      sync_status();
    });
    band_buttons_.push_back(button);
    box_add(bw_box_, button);
  }
  box_add(panel, bw_box_);
  box_add(parent, panel);
}

void App::build_levels_panel(GtkWidget* parent) {
  GtkWidget* panel = make_panel("Speed level", &lvl_note_);
  levels_box_ = mk_box(GTK_ORIENTATION_VERTICAL, 1);
  gtk_widget_set_vexpand(levels_box_, TRUE);
  box_add(panel, levels_box_);

  auto_check_ = gtk_check_button_new_with_label("follow the channel");
  gtk_check_button_set_active(GTK_CHECK_BUTTON(auto_check_), TRUE);
  gtk_widget_add_css_class(auto_check_, "check");
  on_toggled(auto_check_, [this]() {
    if (updating_) return;
    auto_ = gtk_check_button_get_active(GTK_CHECK_BUTTON(auto_check_));
    if (auto_) {
      pick_auto(true);
      render_levels();
    }
    sync_status();
  });
  box_add(panel, auto_check_);
  gtk_widget_set_vexpand(panel, TRUE);
  box_add(parent, panel);
}

void App::build_propagation_panel(GtkWidget* parent) {
  GtkWidget* panel = make_panel("Propagation", &path_note_);
  gtk_label_set_text(GTK_LABEL(path_note_), "AWGN");

  GtkWidget* snr_row = mk_box(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top(snr_row, 2);
  box_add(snr_row, mk_label("S/N", "tiny"));
  snr_scale_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -12, 26, 0.5);
  gtk_scale_set_draw_value(GTK_SCALE(snr_scale_), FALSE);
  gtk_range_set_value(GTK_RANGE(snr_scale_), 9.0);
  gtk_widget_set_hexpand(snr_scale_, TRUE);
  gtk_widget_set_valign(snr_scale_, GTK_ALIGN_CENTER);
  box_add(snr_row, snr_scale_);
  snr_output_ = mk_label("+9.0", "snr-out", 1.0F);
  box_add(snr_row, snr_output_);
  box_add(panel, snr_row);

  GtkWidget* path_row = mk_box(GTK_ORIENTATION_HORIZONTAL, 8);
  box_add(path_row, mk_label("Path", "tiny"));
  path_dd_ = mk_dropdown({"AWGN", "Good fading", "Moderate fading", "Poor fading"}, 0);
  gtk_widget_set_hexpand(path_dd_, TRUE);
  box_add(path_row, path_dd_);
  box_add(panel, path_row);

  qsb_check_ = gtk_check_button_new_with_label("QSB — fade each burst ±1.5 dB");
  gtk_check_button_set_active(GTK_CHECK_BUTTON(qsb_check_), TRUE);
  gtk_widget_add_css_class(qsb_check_, "check");
  box_add(panel, qsb_check_);

  on_value_changed(snr_scale_, [this]() {
    snr_ = gtk_range_get_value(GTK_RANGE(snr_scale_));
    gtk_label_set_text(GTK_LABEL(snr_output_), db_text(snr_).c_str());
    if (auto_) {
      pick_auto(true);
      render_levels();
    }
    have_last_ = false;
    sync_status();
    set_meter(snr_);
  });
  on_selected(path_dd_, [this]() {
    const guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(path_dd_));
    static const char* const paths[] = {"awgn", "good", "moderate", "poor"};
    if (selected < 4) path_ = paths[selected];
    sync_status();
  });
  on_toggled(qsb_check_, [this]() {
    qsb_ = gtk_check_button_get_active(GTK_CHECK_BUTTON(qsb_check_));
  });
  box_add(parent, panel);
}

void App::build_meter_panel(GtkWidget* parent) {
  GtkWidget* panel = make_panel("S-meter", &s_unit_);
  gtk_label_set_text(GTK_LABEL(s_unit_), "S9");
  GtkWidget* meter_box = mk_box(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_margin_top(meter_box, 4);
  meter_.area = gtk_drawing_area_new();
  gtk_widget_set_size_request(meter_.area, -1, 12);
  gtk_widget_set_hexpand(meter_.area, TRUE);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(meter_.area), draw_meter, &meter_, nullptr);
  gtk_widget_add_css_class(meter_.area, "meter");
  box_add(meter_box, meter_.area);
  GtkWidget* cap = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  box_add(cap, mk_label("−12", "meter-cap"));
  GtkWidget* s1 = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(s1, TRUE);
  box_add(cap, s1);
  box_add(cap, mk_label("0", "meter-cap"));
  GtkWidget* s2 = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(s2, TRUE);
  box_add(cap, s2);
  box_add(cap, mk_label("+14", "meter-cap"));
  GtkWidget* s3 = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(s3, TRUE);
  box_add(cap, s3);
  box_add(cap, mk_label("+26 dB", "meter-cap"));
  box_add(meter_box, cap);
  box_add(panel, meter_box);
  box_add(parent, panel);
}

GtkWidget* App::build_main() {
  GtkWidget* main = mk_box(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class(main, "main");

  GtkWidget* scope = mk_box(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class(scope, "scope");
  scope_.area = gtk_drawing_area_new();
  gtk_widget_set_size_request(scope_.area, -1, 176);
  gtk_widget_set_hexpand(scope_.area, TRUE);
  gtk_widget_add_css_class(scope_.area, "waterfall");
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(scope_.area), draw_scope, &scope_, nullptr);
  box_add(scope, scope_.area);

  GtkWidget* axis = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class(axis, "axis");
  box_add(axis, mk_label("−1.6 kHz", "axis"));
  GtkWidget* a1 = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(a1, TRUE);
  box_add(axis, a1);
  box_add(axis, mk_label("−0.8", "axis"));
  GtkWidget* a2 = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(a2, TRUE);
  box_add(axis, a2);
  box_add(axis, mk_label("carrier", "axis-center"));
  GtkWidget* a3 = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(a3, TRUE);
  box_add(axis, a3);
  box_add(axis, mk_label("+0.8", "axis"));
  GtkWidget* a4 = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(a4, TRUE);
  box_add(axis, a4);
  box_add(axis, mk_label("+1.6 kHz", "axis"));
  box_add(scope, axis);
  box_add(main, scope);

  log_scroll_ = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(log_scroll_), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_widget_add_css_class(log_scroll_, "scroll");
  gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(log_scroll_), FALSE);
  gtk_widget_set_vexpand(log_scroll_, TRUE);
  log_box_ = mk_box(GTK_ORIENTATION_VERTICAL, 9);
  gtk_widget_add_css_class(log_box_, "log");
  gtk_widget_set_hexpand(log_box_, TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(log_scroll_), log_box_);
  box_add(main, log_scroll_);

  GtkWidget* compose = mk_box(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class(compose, "compose");
  level_chip_ = mk_label("L04", "lvchip");
  box_add(compose, level_chip_);
  message_ = gtk_entry_new();
  gtk_entry_set_placeholder_text(
      GTK_ENTRY(message_),
      "Message — Enter to transmit through the simulated channel");
  gtk_widget_set_hexpand(message_, TRUE);
  box_add(compose, message_);
  send_button_ = mk_button("Send", "primary");
  on_click(send_button_, [this]() { send_message(widget_text(message_)); });
  on_changed(message_, [this]() { /* compose text is read on send */ });
  g_signal_connect_data(message_, "activate",
                        G_CALLBACK(+[](GtkWidget*, gpointer data) {
                          auto* app = static_cast<App*>(data);
                          app->send_message(widget_text(app->message_));
                        }),
                        this, nullptr, G_CONNECT_DEFAULT);
  box_add(compose, send_button_);
  box_add(main, compose);

  return main;
}

GtkWidget* App::build_statusbar() {
  GtkWidget* status = mk_box(GTK_ORIENTATION_HORIZONTAL, 18);
  gtk_widget_add_css_class(status, "statusbar");
  box_add(status, label_value("LEVEL", &st_level_));
  box_add(status, label_value("MODE", &st_mode_));
  box_add(status, label_value("RATE", &st_rate_));
  box_add(status, label_value("S/N", &st_snr_));
  box_add(status, label_value("BURST", &st_burst_));
  box_add(status, label_value("AIRTIME", &st_air_));
  GtkWidget* spacer = mk_box(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  box_add(status, spacer);
  right_note_ = mk_label("no transmitter keyed · receive-side only", "status-right", 1.0F);
  gtk_widget_set_tooltip_text(right_note_, ("console " + url_).c_str());
  footer_ = right_note_;
  box_add(status, right_note_);
  return status;
}

// -------------------------------------------------------------------- state
const Profile* App::current_profile() const {
  for (const Profile& profile : profiles_) {
    if (profile.id == profile_) return &profile;
  }
  return profiles_.empty() ? nullptr : &profiles_.front();
}

const Rung* App::current_mode() const {
  const Profile* profile = current_profile();
  if (profile == nullptr || profile->modes.empty()) return nullptr;
  return &profile->modes[static_cast<std::size_t>(mode_index())];
}

int App::mode_index() const {
  const Profile* profile = current_profile();
  if (profile == nullptr || profile->modes.empty()) return 0;
  return std::clamp(level_, 0, static_cast<int>(profile->modes.size()) - 1);
}

void App::pick_auto(bool force) {
  if (!auto_ && !force) return;
  const Profile* profile = current_profile();
  if (profile == nullptr || profile->modes.empty()) return;
  int best = 0;
  for (std::size_t i = 0; i < profile->modes.size(); ++i) {
    if (snr_ - 3.0 >= profile->modes[i].thr) best = static_cast<int>(i);
  }
  level_ = best;
}

void App::render_bands() {
  for (std::size_t i = 0;
       i < band_buttons_.size() && i < sizeof(k_bands) / sizeof(k_bands[0]); ++i) {
    if (std::string(k_bands[i].id) == profile_) {
      gtk_widget_add_css_class(band_buttons_[i], "on");
    } else {
      gtk_widget_remove_css_class(band_buttons_[i], "on");
    }
  }
  int hz = 0;
  for (const Band& band : k_bands) {
    if (profile_ == band.id) hz = band.hz;
  }
  if (hz == 0) {
    const Profile* profile = current_profile();
    if (profile != nullptr) hz = static_cast<int>(std::lround(profile->bw_hz));
  }
  gtk_label_set_text(GTK_LABEL(bw_note_), (std::to_string(hz) + " Hz").c_str());
}

void App::render_levels() {
  clear_box(levels_box_);
  const Profile* profile = current_profile();
  if (profile == nullptr) return;
  for (std::size_t i = 0; i < profile->modes.size(); ++i) {
    const Rung& rung = profile->modes[i];
    GtkWidget* button = mk_button("");
    gtk_widget_add_css_class(button, "level-row");
    if (static_cast<int>(i) == level_) gtk_widget_add_css_class(button, "on");
    GtkWidget* row = mk_box(GTK_ORIENTATION_HORIZONTAL, 7);
    GtkWidget* number = mk_label(level_text(static_cast<int>(i)), "level-n");
    gtk_widget_set_size_request(number, 24, -1);
    box_add(row, number);
    GtkWidget* name = mk_label(rung.label, "level-t");
    gtk_widget_set_hexpand(name, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    box_add(row, name);
    box_add(row, mk_label(fixed(rung.bps, 0), "level-r", 1.0F));
    gtk_button_set_child(GTK_BUTTON(button), row);
    gtk_widget_set_tooltip_text(
        button, (rung.label + " · " + fixed(rung.bps, 0) + " bps · measured " +
                 db_text(rung.thr) + " dB at 10 % block error")
                    .c_str());
    const int selected = static_cast<int>(i);
    on_click(button, [this, selected]() {
      level_ = selected;
      auto_ = false;
      updating_ = true;
      gtk_check_button_set_active(GTK_CHECK_BUTTON(auto_check_), FALSE);
      updating_ = false;
      render_levels();
      sync_status();
    });
    box_add(levels_box_, button);
  }
  gtk_label_set_text(GTK_LABEL(lvl_note_), auto_ ? "auto" : "manual");
}

void App::sync_status() {
  const Profile* profile = current_profile();
  const Rung* mode = current_mode();
  if (profile == nullptr || mode == nullptr) {
    gtk_label_set_text(GTK_LABEL(st_level_), "—");
    gtk_label_set_text(GTK_LABEL(st_mode_), "—");
    gtk_label_set_text(GTK_LABEL(st_rate_), "—");
    return;
  }
  const std::string level = level_text(mode_index());
  gtk_label_set_text(GTK_LABEL(st_level_), level.c_str());
  gtk_label_set_text(GTK_LABEL(st_mode_), mode->label.c_str());
  gtk_label_set_text(GTK_LABEL(st_rate_), (fixed(mode->bps, 0) + " bps").c_str());
  gtk_label_set_text(GTK_LABEL(st_snr_),
                     (have_last_ ? db_text(last_db_) + " dB" : std::string("—")).c_str());
  gtk_label_set_text(GTK_LABEL(level_chip_),
                     (level + " · " + fixed(mode->bps, 0) + " bps").c_str());
  gtk_label_set_text(GTK_LABEL(lvl_note_), auto_ ? "auto" : "manual");

  static const char* const path_names[] = {"AWGN", "GOOD FADING", "MODERATE FADING",
                                           "POOR FADING"};
  const int path = std::clamp(path_index_, 0, 3);
  gtk_label_set_text(GTK_LABEL(path_note_), path_names[path]);
  int hz = 0;
  for (const Band& band : k_bands) {
    if (profile_ == band.id) hz = band.hz;
  }
  if (hz == 0) hz = static_cast<int>(std::lround(profile->bw_hz));
  gtk_label_set_text(GTK_LABEL(bw_note_), (std::to_string(hz) + " Hz").c_str());
  set_meter(have_last_ ? last_db_ : snr_);
}

void App::set_meter(double db) {
  meter_.db = db;
  if (meter_.area != nullptr) gtk_widget_queue_draw(meter_.area);
  std::string unit;
  if (db > 12.0) {
    unit = "S9+" + std::to_string(static_cast<int>(std::lround(db - 12.0)));
  } else if (db > 6.0) {
    unit = "S9";
  } else {
    const int s = std::clamp(
        static_cast<int>(std::lround(9.0 + (db - 6.0) / 6.0)), 1, 9);
    unit = "S" + std::to_string(s);
  }
  if (s_unit_ != nullptr) gtk_label_set_text(GTK_LABEL(s_unit_), unit.c_str());
}

void App::set_lamp(const std::string& state) {
  gtk_widget_remove_css_class(lamp_, "tx");
  if (state == "tx") {
    gtk_widget_add_css_class(lamp_, "tx");
    gtk_label_set_text(GTK_LABEL(lamp_text_), "TX");
  } else if (state == "rx") {
    gtk_label_set_text(GTK_LABEL(lamp_text_), "RX");
  } else {
    gtk_label_set_text(GTK_LABEL(lamp_text_), "READY");
  }
}

void App::set_busy(bool busy) {
  busy_ = busy;
  if (send_button_ != nullptr) gtk_widget_set_sensitive(send_button_, !busy);
  if (rad_listen_ != nullptr) {
    gtk_widget_set_sensitive(rad_listen_, !busy && radio_connected_);
  }
}

void App::render_scope_hint() {
  scope_.hint =
      "no radio connected\n\nDiscover an HL2, or send a message through the simulated channel";
  scope_.live.clear();
  scope_.live_w = 0;
  scope_.live_h = 0;
  scope_.burst.clear();
  scope_.burst_w = 0;
  scope_.burst_h = 0;
  scope_.idle = false;
  if (scope_.area != nullptr) gtk_widget_queue_draw(scope_.area);
}

// --------------------------------------------------------------------- text
void App::log_to_end() {
  if (log_scroll_ == nullptr) return;
  // Let the new row be allocated before asking the adjustment where the end
  // is; an idle callback can run ahead of the layout pass.
  g_timeout_add(
      20,
      +[](gpointer data) -> gboolean {
        auto* app = static_cast<App*>(data);
        if (app->log_scroll_ == nullptr) return G_SOURCE_REMOVE;
        GtkAdjustment* adjustment =
            gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(app->log_scroll_));
        gtk_adjustment_set_value(adjustment, gtk_adjustment_get_upper(adjustment) -
                                                gtk_adjustment_get_page_size(adjustment));
        return G_SOURCE_REMOVE;
      },
      this);
}

void App::append_note(const std::string& text, const char* kind) {
  if (log_box_ == nullptr) return;
  GtkWidget* label = mk_label("· " + text, "note");
  if (kind != nullptr) gtk_widget_add_css_class(label, kind);
  gtk_label_set_wrap(GTK_LABEL(label), TRUE);
  gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars(GTK_LABEL(label), 92);
  gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
  box_add(log_box_, label);
  log_to_end();
}

void App::append_message(const std::string& direction, const std::string& text,
                         const std::string& meta) {
  if (log_box_ == nullptr) return;
  const bool tx = direction == "tx";

  GtkWidget* card = mk_box(GTK_ORIENTATION_VERTICAL, 3);
  gtk_widget_add_css_class(card, "msg");
  gtk_widget_add_css_class(card, tx ? "tx" : "rx");

  GtkWidget* head = mk_box(GTK_ORIENTATION_HORIZONTAL, 9);
  gtk_widget_add_css_class(head, "msg-head");
  GtkWidget* name = mk_label(tx ? "TX" : "RX", "msg-dir");
  gtk_widget_add_css_class(name, tx ? "tx" : "rx");
  box_add(head, name);
  box_add(head, mk_label(clock_now(), "msg-meta"));
  std::size_t start = 0;
  while (start <= meta.size() && !meta.empty()) {
    const std::size_t next = meta.find(" · ", start);
    const std::string chip =
        trim_copy(meta.substr(start, next == std::string::npos ? std::string::npos : next - start));
    if (!chip.empty()) box_add(head, mk_label(chip, "msg-meta"));
    if (next == std::string::npos) break;
    start = next + 3;
  }
  if (tx) gtk_widget_set_halign(head, GTK_ALIGN_END);
  box_add(card, head);

  GtkWidget* body = mk_label(text, "msg-text");
  gtk_label_set_wrap(GTK_LABEL(body), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(body), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(body), 62);
  gtk_label_set_selectable(GTK_LABEL(body), TRUE);
  gtk_widget_set_halign(body, GTK_ALIGN_START);
  box_add(card, body);

  gtk_widget_set_halign(card, tx ? GTK_ALIGN_END : GTK_ALIGN_START);
  box_add(log_box_, card);
  log_to_end();
}

// ------------------------------------------------------------------- render
std::string dial_text(double hz) {
  const std::string digits = fixed(hz / 1e6, 6);
  const std::size_t dot = digits.find('.');
  if (dot == std::string::npos || digits.size() < dot + 7) return digits;
  return digits.substr(0, dot + 4) + "." + digits.substr(dot + 4);
}

std::string protocol_text(const Json& protocol) {
  if (protocol.type != Json::Type::Object) return "";
  std::string text;
  const std::string profile = protocol.get_str("profile");
  if (!profile.empty()) {
    text += " · " + profile + " " +
            std::to_string(static_cast<int>(std::lround(protocol.get_num("occupied_hz")))) +
            " Hz";
    const Json* mcs = protocol.get("mcs");
    if (mcs != nullptr && mcs->type == Json::Type::Number) {
      text += " · L" + std::to_string(static_cast<int>(std::lround(mcs->number))) + " " +
              db_text(protocol.get_num("mcs_margin_db")) + " dB";
      if (protocol.get_bool("mcs_margin_low")) text += " (below target)";
    }
    const Json* next = protocol.get("next_mcs");
    if (next != nullptr && next->type == Json::Type::Number) {
      text += " · next L" + std::to_string(static_cast<int>(std::lround(next->number))) +
              " @ " + db_text(protocol.get_num("next_mcs_snr_db")) + " dB";
    }
  }
  return text;
}

void App::render(const Status& status) {
  if (!status.error.empty()) {
    gtk_label_set_text(GTK_LABEL(right_note_), ("console offline: " + status.error).c_str());
    gtk_label_set_text(GTK_LABEL(rad_state_), "console offline");
    return;
  }
  radio_info_ = status.radio;
  radio_connected_ = status.radio.get_bool("connected");
  host_info_ = status.services.at("host");
  tci_info_ = status.tci;
  cat_info_ = status.cat;

  gtk_label_set_text(GTK_LABEL(right_note_), "no transmitter keyed · receive-side only");
  if (radio_connected_) {
    gtk_label_set_text(GTK_LABEL(dial_value_),
                       dial_text(status.radio.get_num("freq_hz")).c_str());
  } else if (status.cat.get_bool("connected")) {
    gtk_label_set_text(GTK_LABEL(dial_value_),
                       dial_text(status.cat.get_num("freq_hz")).c_str());
  }
  render_radio();
  render_services();
  render_cat();
  render_tci();
  if (!status.spectrum.empty()) push_spectrum(status.spectrum);
  sync_status();
}

void App::render_radio() {
  const bool connected = radio_connected_;
  gtk_widget_remove_css_class(rad_led_, "on");
  gtk_widget_remove_css_class(rad_led_, "off");
  gtk_widget_add_css_class(rad_led_, connected ? "on" : "off");

  if (connected) {
    const std::string board = radio_info_.get_str("board", "HL2");
    const std::string firmware = radio_info_.get_str("firmware", "?");
    const std::string mac = radio_info_.get_str("mac", "no mac");
    const std::string line1 = board + " · fw " + firmware + " · " + mac;
    const std::string line2 =
        fixed(radio_info_.get_num("freq_hz") / 1e6, 6) + " MHz · " +
        std::to_string(static_cast<int>(std::lround(radio_info_.get_num("rate") / 1000.0))) +
        " kHz · LNA " + std::to_string(static_cast<int>(std::lround(radio_info_.get_num("lna_db")))) +
        " dB";
    gtk_label_set_text(GTK_LABEL(rad_state_), (line1 + "\n" + line2).c_str());
  } else {
    gtk_label_set_text(GTK_LABEL(rad_state_),
                       "no radio — broadcast a discovery or type an address");
  }

  gtk_button_set_label(GTK_BUTTON(rad_connect_), connected ? "Disconnect" : "Connect");
  gtk_widget_set_sensitive(rad_ptt_, connected);
  gtk_widget_set_sensitive(rad_listen_, connected && !busy_);
  gtk_widget_set_sensitive(rad_sim_, connected);
  gtk_widget_set_sensitive(rad_air_, connected);
  gtk_widget_remove_css_class(rad_ptt_, "on");
  if (connected && radio_info_.get_bool("ptt")) gtk_widget_add_css_class(rad_ptt_, "on");
  gtk_widget_remove_css_class(rad_sim_, "on");
  gtk_widget_remove_css_class(rad_air_, "on");
  if (connected && radio_air_) {
    gtk_widget_add_css_class(rad_air_, "on");
  } else {
    gtk_widget_add_css_class(rad_sim_, "on");
  }
  gtk_widget_remove_css_class(badge_, "on");
  if (connected) {
    gtk_widget_add_css_class(badge_, "on");
    gtk_label_set_text(GTK_LABEL(badge_), "HL2 CONNECTED");
  } else {
    gtk_label_set_text(GTK_LABEL(badge_), "SIMULATED IONOSPHERE");
  }
  if (connected && radio_info_.get_bool("ptt")) set_lamp("tx");
}

void App::render_services() {
  const bool running = host_info_.get_bool("running");
  gtk_button_set_label(GTK_BUTTON(svc_start_), running ? "Stop modem host" : "Start modem host");
  const Json& protocol = host_info_.at("protocol");
  if (running) {
    gtk_label_set_text(GTK_LABEL(svc_note_),
                       protocol.get_bool("linked") ? "linked" : "idle");
    const std::string mycall = protocol.get_str("mycall", "N0CALL");
    const std::string bandwidth =
        std::to_string(static_cast<int>(std::lround(protocol.get_num("bandwidth", 2300))));
    std::string state = mycall + " · BW" + bandwidth + protocol_text(protocol) + " · ";
    if (protocol.get_bool("linked")) {
      state += "linked to " + protocol.get_str("peer", "?");
    } else {
      state += "listening on 8300";
    }
    const double rx = protocol.get_num("bytes_rx");
    if (rx > 0.0) {
      state += "\n" + fixed(protocol.get_num("bytes_tx"), 0) + " B out · " + fixed(rx, 0) +
               " B in";
    }
    gtk_label_set_text(GTK_LABEL(svc_state_), state.c_str());

    const Json& log = host_info_.at("log");
    std::string lines;
    const std::size_t count = std::min<std::size_t>(4, log.length());
    for (std::size_t i = 0; i < count; ++i) {
      const Json& item = log.at(log.length() - 1 - i);
      std::string line = item.type == Json::Type::String ? item.text : "";
      if (line.size() > 44) line = line.substr(0, 44);
      if (!lines.empty()) lines += "\n";
      lines += line;
    }
    gtk_label_set_text(GTK_LABEL(svc_log_), lines.c_str());
  } else {
    gtk_label_set_text(GTK_LABEL(svc_note_), "off");
    gtk_label_set_text(GTK_LABEL(svc_state_),
                       "modem host off — PAT and VarAC have nothing to attach to");
    gtk_label_set_text(GTK_LABEL(svc_log_), "");
  }
}

void App::render_cat() {
  const bool connected = cat_info_.get_bool("connected");
  gtk_button_set_label(GTK_BUTTON(cat_connect_), connected ? "Disconnect CAT" : "Connect CAT");
  gtk_widget_set_sensitive(cat_ptt_, connected);
  gtk_widget_remove_css_class(cat_ptt_, "on");
  if (connected && cat_info_.get_bool("ptt")) gtk_widget_add_css_class(cat_ptt_, "on");
  gtk_label_set_text(GTK_LABEL(cat_note_),
                     connected ? (cat_info_.get_bool("rigctld") ? "rigctld" : "linked")
                               : "hamlib");
  if (!connected) {
    gtk_label_set_text(GTK_LABEL(cat_state_), "no CAT session");
    return;
  }
  const double freq = cat_info_.get_num("freq_hz");
  const std::string mode = cat_info_.get_str("mode", "?");
  std::string state = fixed(freq / 1e6, 6) + " MHz · " + mode;
  const double passband = cat_info_.get_num("passband");
  if (passband > 0.0) state += " " + fixed(passband, 0);
  state += std::string(" · PTT ") + (cat_info_.get_bool("ptt") ? "ON" : "off") + " · S ";
  const Json* strength = cat_info_.get("strength");
  state += strength != nullptr && strength->type == Json::Type::Number ? fixed(strength->number, 0)
                                                                      : "—";
  const double model = cat_info_.get_num("model");
  const std::string device = cat_info_.get_str("device");
  state += model > 0.0 ? "\nmodel " + fixed(model, 0) + (device.empty() ? "" : " on " + device)
                       : "\nexternal rigctld";
  const std::string error = cat_info_.get_str("error");
  if (!error.empty()) state += "\n" + error;
  gtk_label_set_text(GTK_LABEL(cat_state_), state.c_str());

  if (freq > 0.0 && !gtk_widget_has_focus(cat_freq_)) {
    set_widget_text(cat_freq_, fixed(freq / 1e6, 6));
  }
  if (!mode.empty() && !gtk_widget_has_focus(cat_mode_)) {
    static const char* const modes[] = {"USB", "LSB", "CWU", "CWL", "AM", "FM", "DIGU", "DIGL"};
    for (guint i = 0; i < 8; ++i) {
      if (mode == modes[i]) gtk_drop_down_set_selected(GTK_DROP_DOWN(cat_mode_), i);
    }
  }
}

void App::render_tci() {
  const bool connected = tci_info_.get_bool("connected");
  gtk_button_set_label(GTK_BUTTON(tci_connect_),
                       connected ? "Disconnect TCI" : "Connect TCI");
  gtk_widget_set_sensitive(tci_ptt_, connected);
  gtk_widget_remove_css_class(tci_ptt_, "on");
  if (connected && tci_info_.get_bool("ptt")) gtk_widget_add_css_class(tci_ptt_, "on");
  if (!connected) {
    gtk_label_set_text(GTK_LABEL(tci_state_), "no TCI session");
    return;
  }
  const std::string device = tci_info_.get_str("device", "TCI");
  const std::string state =
      device + " · " + tci_info_.get_str("mode", "?") + " · " +
      fixed(tci_info_.get_num("vfo_hz") / 1e6, 6) + " MHz\n" +
      std::to_string(static_cast<long long>(tci_info_.get_num("rx_frames"))) + " rx / " +
      std::to_string(static_cast<long long>(tci_info_.get_num("tx_frames"))) + " tx frames";
  gtk_label_set_text(GTK_LABEL(tci_state_), state.c_str());
}

void App::push_spectrum(const std::vector<unsigned char>& row) {
  scroll_scope(row, false);
}

void App::scroll_scope(const std::vector<unsigned char>& row, bool idle) {
  if (row.empty() || scope_.area == nullptr) return;
  int width = gtk_widget_get_width(scope_.area);
  if (width <= 0) width = 400;
  const int height = 160;
  if (scope_.live_w != width || scope_.live_h != height) {
    scope_.live_w = width;
    scope_.live_h = height;
    scope_.live.assign(static_cast<std::size_t>(width) * height, 0);
    // Seed the whole plane with the first row.  A single 2 px strip on a black
    // background looks like a dead receiver; repeating it reads as a band that
    // has been open for a moment, which is what the page shows.
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const std::size_t source =
            static_cast<std::size_t>(x) * row.size() / static_cast<std::size_t>(width);
        scope_.live[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                    static_cast<std::size_t>(x)] = row[std::min(source, row.size() - 1)];
      }
    }
  }
  scope_.idle = idle;
  const std::size_t stride = static_cast<std::size_t>(width);
  std::memmove(scope_.live.data() + 2 * stride, scope_.live.data(),
               static_cast<std::size_t>(height - 2) * stride);
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < width; ++x) {
      const std::size_t source = static_cast<std::size_t>(x) * row.size() /
                                 static_cast<std::size_t>(width);
      scope_.live[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x)] =
          row[std::min(source, row.size() - 1)];
    }
  }
  gtk_widget_queue_draw(scope_.area);
}

void App::idle_row() {
  if (scope_.area == nullptr || radio_connected_) return;
  int width = gtk_widget_get_width(scope_.area);
  if (width <= 0) return;
  static std::mt19937 generator(std::random_device{}());
  std::uniform_real_distribution<double> noise(0.0, 22.0);
  const double now =
      std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  const double drift = 26.0 + 8.0 * std::sin(now / 4.2);
  std::vector<unsigned char> row(static_cast<std::size_t>(width));
  for (int x = 0; x < width; ++x) {
    row[static_cast<std::size_t>(x)] = static_cast<unsigned char>(
        std::clamp(std::lround(drift + noise(generator)), 0L, 255L));
  }
  scroll_scope(row, true);
}

void App::take_burst(const Json& waterfall) {
  if (waterfall.type != Json::Type::Object) return;
  const int width = static_cast<int>(waterfall.get_num("w"));
  const int height = static_cast<int>(waterfall.get_num("h"));
  const std::vector<unsigned char> data = base64_decode(waterfall.get_str("data"));
  if (width <= 0 || height <= 0 ||
      data.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) {
    return;
  }
  scope_.burst = data;
  scope_.burst_w = width;
  scope_.burst_h = height;
  scope_.burst_until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  gtk_widget_queue_draw(scope_.area);
}

// ------------------------------------------------------------------- radio
void App::discover_radio() {
  clear_box(rad_list_);
  box_add(rad_list_, mk_label("broadcasting to 255.255.255.255:1024…", "hint"));
  queue([this]() {
    try {
      const Json found = client_->post("/api/radio/discover", "{}");
      ui([this, found]() {
        clear_box(rad_list_);
        const Json& radios = found.at("radios");
        if (radios.length() == 0) {
          box_add(rad_list_,
                  mk_label("no radio answered — check power, cable and subnet", "hint bad"));
          return;
        }
        for (std::size_t i = 0; i < radios.length(); ++i) {
          const Json radio = radios.at(i);
          GtkWidget* button = mk_button("");
          gtk_widget_add_css_class(button, "found");
          GtkWidget* lines = mk_box(GTK_ORIENTATION_VERTICAL, 1);
          box_add(lines, mk_label(radio.get_str("board", "HL2"), "found-title"));
          box_add(lines, mk_label(radio.get_str("ip") + " · " + radio.get_str("mac"), "found-meta"));
          box_add(lines, mk_label("fw " + radio.get_str("firmware", "?"), "found-meta"));
          gtk_button_set_child(GTK_BUTTON(button), lines);
          on_click(button, [this, radio]() {
            set_widget_text(rad_ip_, radio.get_str("ip"));
            connect_radio(&radio);
          });
          box_add(rad_list_, button);
        }
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() {
        clear_box(rad_list_);
        box_add(rad_list_, mk_label(message, "hint bad"));
      });
    }
  });
}

void App::connect_radio(const Json* found) {
  const std::string ip = found != nullptr ? found->get_str("ip") : widget_text(rad_ip_);
  if (ip.empty()) {
    append_note("radio: an address is required", "bad");
    return;
  }
  static const int rates[] = {48000, 96000, 192000};
  const guint rate_index =
      std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(rad_rate_)), 2);
  const long long frequency =
      std::llround(std::atof(widget_text(rad_freq_).c_str()) * 1e6);
  const int lna = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(rad_lna_));
  const int drive = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(rad_drive_));
  std::string body = "{\"ip\":\"" + json_quote(ip) + "\",\"rate\":" +
                     std::to_string(rates[rate_index]) + ",\"freq_hz\":" +
                     std::to_string(frequency) + ",\"lna_db\":" + std::to_string(lna) +
                     ",\"drive\":" + std::to_string(drive);
  if (found != nullptr) {
    for (const char* key : {"mac", "board", "firmware"}) {
      const std::string value = found->get_str(key);
      if (!value.empty()) body += ",\"" + std::string(key) + "\":\"" + json_quote(value) + "\"";
    }
  }
  body += "}";
  gtk_widget_set_sensitive(rad_connect_, FALSE);
  queue([this, body, ip]() {
    try {
      const Json reply = client_->post("/api/radio/connect", body);
      ui([this, reply, ip]() {
        radio_info_ = reply;
        radio_connected_ = true;
        radio_air_ = false;
        set_widget_text(rad_ip_, ip);
        append_note("radio connected: " + reply.get_str("board", "HL2") + " · " +
                        fixed(reply.get_num("freq_hz") / 1e6, 6) + " MHz · " +
                        std::to_string(static_cast<int>(
                            std::lround(reply.get_num("rate") / 1000.0))) +
                        " kHz · receive only until you choose On air");
        render_radio();
        gtk_widget_set_sensitive(rad_connect_, TRUE);
        refresh_now();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() {
        append_note("radio: " + message, "bad");
        render_radio();
        gtk_widget_set_sensitive(rad_connect_, TRUE);
      });
    }
  });
}

void App::disconnect_radio() {
  queue([this]() {
    try {
      client_->post("/api/radio/disconnect", "{}");
    } catch (const std::exception&) {
      // The radio may already be gone; clearing the panel is still correct.
    }
    ui([this]() {
      radio_connected_ = false;
      radio_info_ = Json{};
      radio_air_ = false;
      render_scope_hint();
      append_note("radio disconnected — back to the simulated ionosphere");
      render_radio();
      refresh_now();
    });
  });
}

void App::push_radio_settings() {
  if (!radio_connected_) return;
  static const int rates[] = {48000, 96000, 192000};
  const guint rate_index =
      std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(rad_rate_)), 2);
  const long long frequency =
      std::llround(std::atof(widget_text(rad_freq_).c_str()) * 1e6);
  if (frequency <= 0) return;
  const int lna = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(rad_lna_));
  const int drive = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(rad_drive_));
  const std::string body =
      "{\"rate\":" + std::to_string(rates[rate_index]) + ",\"freq_hz\":" +
      std::to_string(frequency) + ",\"lna_db\":" + std::to_string(lna) +
      ",\"drive\":" + std::to_string(drive) + "}";
  queue([this, body]() {
    try {
      const Json reply = client_->post("/api/radio/set", body);
      ui([this, reply]() {
        radio_info_ = reply;
        render_radio();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("radio: " + message, "bad"); });
    }
  });
}

void App::toggle_radio_ptt() {
  if (!radio_connected_) return;
  const bool on = !radio_info_.get_bool("ptt");
  const std::string body = std::string("{\"ptt\":") + (on ? "true" : "false") + "}";
  queue([this, body, on]() {
    try {
      const Json reply = client_->post("/api/radio/set", body);
      ui([this, reply, on]() {
        radio_info_ = reply;
        set_lamp(on ? "tx" : "rx");
        render_radio();
        append_note(on ? "PTT down — carrier keyed at drive " +
                             fixed(reply.get_num("drive"), 0)
                       : "PTT up");
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("radio: " + message, "bad"); });
    }
  });
}

void App::radio_listen() {
  if (!radio_connected_ || busy_) return;
  set_busy(true);
  append_note("listening on " + fixed(radio_info_.get_num("freq_hz") / 1e6, 6) +
              " MHz for 3 s…");
  const std::string profile = profile_;
  const int level = mode_index();
  queue([this, profile, level]() {
    const std::string body = "{\"profile\":\"" + json_quote(profile) + "\",\"mcs\":" +
                             std::to_string(level) + ",\"seconds\":3}";
    try {
      const Json reply = client_->post("/api/radio/decode", body);
      ui([this, reply, level]() {
        take_burst(reply.at("waterfall"));
        const Json& attempt = reply.at("attempts").at(0);
        if (attempt.get_bool("header_ok")) {
          const Json& blocks = attempt.at("blocks_ok");
          int ok = 0;
          for (std::size_t i = 0; i < blocks.length(); ++i) {
            if (blocks.at(i).type == Json::Type::Bool && blocks.at(i).boolean) ++ok;
          }
          append_message("rx", attempt.get_str("decoded", "(header ok, payload not recovered)"),
                         "radio · " + std::to_string(ok) + "/" +
                             std::to_string(blocks.length()) + " blocks · " +
                             db_text(attempt.get_num("reported_snr")) + " dB");
          append_note("decoded " + fixed(reply.get_num("captured_s"), 1) + " s of air in " +
                      fixed(reply.get_num("elapsed_s"), 1) + " s");
        } else {
          append_note("nothing decoded — header lost in " +
                          fixed(reply.get_num("captured_s"), 1) + " s of captured air",
                      "warn");
        }
        set_busy(false);
        render_radio();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() {
        append_note("radio: " + message, "bad");
        set_busy(false);
        render_radio();
      });
    }
  });
}

void App::radio_transmit(const std::string& text) {
  const std::string profile = profile_;
  const int level = mode_index();
  const int drive = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(rad_drive_));
  const Rung* mode = current_mode();
  append_message("tx", text,
                 level_text(mode_index()) + " · " +
                     fixed(mode == nullptr ? 0.0 : mode->bps, 0) + " bps · on air");
  set_lamp("tx");
  queue([this, profile, level, text, drive]() {
    const std::string body = "{\"profile\":\"" + json_quote(profile) + "\",\"mcs\":" +
                             std::to_string(level) + ",\"text\":\"" + json_quote(text) +
                             "\",\"drive\":" + std::to_string(drive) + "}";
    try {
      const Json reply = client_->post("/api/radio/transmit", body);
      ui([this, reply]() {
        const std::string error = reply.get_str("error");
        const double air = reply.get_num("airtime_s");
        if (reply.get_bool("ok", true) == false || !error.empty()) {
          append_note("burst cut short — " + fixed(air, 2) + " s of " +
                          fixed(reply.get_num("expected_s"), 2) + " s went out: " + error,
                      "bad");
          gtk_label_set_text(GTK_LABEL(st_air_), (fixed(air, 2) + " s").c_str());
          gtk_label_set_text(GTK_LABEL(st_burst_),
                             (fixed(reply.at("sent").get_num("blocks"), 0) + " blk").c_str());
          set_lamp("rx");
          return;
        }
        append_note("keyed " + fixed(air, 2) + " s at drive " +
                    fixed(reply.get_num("drive"), 0) +
                    " · one half-duplex radio cannot hear its own burst — Listen with a "
                    "second receiver on frequency");
        gtk_label_set_text(GTK_LABEL(st_air_), (fixed(air, 2) + " s").c_str());
        gtk_label_set_text(GTK_LABEL(st_burst_),
                           (fixed(reply.at("sent").get_num("blocks"), 0) + " blk").c_str());
        set_lamp("rx");
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() {
        append_note("radio: " + message, "bad");
        set_lamp("rx");
      });
    }
  });
}

// ---------------------------------------------------------------- services
void App::toggle_services() {
  const bool running = host_info_.get_bool("running");
  if (running) {
    queue([this]() {
      try {
        const Json reply = client_->post("/api/services/stop", "{}");
        ui([this, reply]() {
          host_info_ = reply.at("host");
          render_services();
          append_note("modem host stopped; the ports are free again");
          refresh_now();
        });
      } catch (const std::exception& e) {
        const std::string message = e.what();
        ui([this, message]() { append_note("services: " + message, "bad"); });
      }
    });
    return;
  }
  const std::string mycall = trim_copy(widget_text(mycall_));
  const std::string body = "{\"mycall\":\"" +
                           json_quote(mycall.empty() ? "N0CALL" : mycall) +
                           "\",\"snr\":" + fixed(snr_, 1) + ",\"channel\":\"" +
                           json_quote(path_) + "\"}";
  queue([this, body]() {
    try {
      const Json reply = client_->post("/api/services/start", body);
      ui([this, reply]() {
        host_info_ = reply.at("host");
        render_services();
        append_note("modem host listening on 8300 (commands) and 8301 (data) — point PAT "
                    "or VarAC at localhost:8300");
        refresh_now();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("services: " + message, "bad"); });
    }
  });
}

void App::host_command(const std::string& line, const std::string& note) {
  const std::string body = "{\"line\":\"" + json_quote(line) + "\",\"snr\":" + fixed(snr_, 1) +
                           "}";
  queue([this, body, note]() {
    try {
      const Json reply = client_->post("/api/services/command", body);
      ui([this, reply, note]() {
        host_info_ = reply.at("host");
        render_services();
        if (!note.empty()) append_note(note);
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("services: " + message, "bad"); });
    }
  });
}

void App::apply_bandwidth(int hz) {
  host_command("BW" + std::to_string(hz),
               "bandwidth set to " + std::to_string(hz) + " Hz for the modem host");
}

std::string upper_copy(std::string text) {
  for (char& character : text) {
    character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
  }
  return text;
}

void App::connect_link() {
  const std::string me = upper_copy(trim_copy(widget_text(mycall_)));
  const std::string to = upper_copy(trim_copy(widget_text(to_call_)));
  if (to.empty()) {
    append_note("put a callsign in TO before connecting", "warn");
    return;
  }
  const bool running = host_info_.get_bool("running");
  const double snr = snr_;
  const std::string path = path_;
  queue([this, me, to, running, snr, path]() {
    try {
      Json host = host_info_;
      if (!running) {
        const std::string body = "{\"mycall\":\"" +
                                 json_quote(me.empty() ? "N0CALL" : me) +
                                 "\",\"snr\":" + fixed(snr, 1) + ",\"channel\":\"" +
                                 json_quote(path) + "\"}";
        const Json started = client_->post("/api/services/start", body);
        host = started.at("host");
      }
      const std::string snr_text = fixed(snr, 1);
      client_->post("/api/services/command",
                    "{\"line\":\"MYCALL " + json_quote(me) + "\",\"snr\":" + snr_text + "}");
      const Json reply = client_->post(
          "/api/services/command",
          "{\"line\":\"CONNECT " + json_quote(me) + " " + json_quote(to) + "\",\"snr\":" +
              snr_text + "}");
      host = reply.at("host");
      ui([this, host, to]() {
        host_info_ = host;
        render_services();
        append_note("linked to " + to +
                    " through the modem host — bytes written to 8301 cross the modem");
        refresh_now();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("services: " + message, "bad"); });
    }
  });
}

void App::abort_link() {
  if (!host_info_.get_bool("running")) {
    append_note("nothing to abort: the modem host is off", "warn");
    return;
  }
  host_command("ABORT", "link aborted");
}

// --------------------------------------------------------------------- tci
void App::toggle_tci() {
  if (tci_info_.get_bool("connected")) {
    queue([this]() {
      try {
        client_->post("/api/tci/disconnect", "{}");
        ui([this]() {
          tci_info_ = Json{};
          render_tci();
          append_note("TCI session closed");
        });
      } catch (const std::exception& e) {
        const std::string message = e.what();
        ui([this, message]() { append_note("tci: " + message, "bad"); });
      }
    });
    return;
  }
  const std::string url = trim_copy(widget_text(tci_url_));
  const long long frequency =
      std::llround(std::atof(widget_text(rad_freq_).c_str()) * 1e6);
  const std::string body = "{\"url\":\"" + json_quote(url) + "\",\"freq_hz\":" +
                           std::to_string(frequency) + ",\"mode\":\"USB\"}";
  queue([this, body]() {
    try {
      const Json reply = client_->post("/api/tci/connect", body);
      ui([this, reply]() {
        tci_info_ = reply;
        render_tci();
        append_note("TCI connected: " + reply.get_str("device", reply.get_str("url", "TCI")) +
                    " · " + fixed(reply.get_num("vfo_hz") / 1e6, 6) + " MHz");
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("tci: " + message, "bad"); });
    }
  });
}

void App::tci_ptt() {
  if (!tci_info_.get_bool("connected")) return;
  const bool on = !tci_info_.get_bool("ptt");
  const std::string body = std::string("{\"ptt\":") + (on ? "true" : "false") + "}";
  queue([this, body, on]() {
    try {
      const Json reply = client_->post("/api/tci/set", body);
      ui([this, reply, on]() {
        tci_info_ = reply;
        set_lamp(on ? "tx" : "rx");
        render_tci();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("tci: " + message, "bad"); });
    }
  });
}

// --------------------------------------------------------------------- cat
std::string url_encode(const std::string& text) {
  static const char* const hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char character : text) {
    if (std::isalnum(character) || character == '-' || character == '_' || character == '.' ||
        character == '~') {
      out.push_back(static_cast<char>(character));
    } else {
      out.push_back('%');
      out.push_back(hex[character >> 4]);
      out.push_back(hex[character & 0x0F]);
    }
  }
  return out;
}

std::string json_scalar_text(const Json& value) {
  if (value.type == Json::Type::String) return value.text;
  if (value.type == Json::Type::Number) return fixed(value.number, 0);
  if (value.type == Json::Type::Bool) return value.boolean ? "true" : "false";
  return "";
}

void App::load_rigs(const std::string& query) {
  queue([this, query]() {
    try {
      const Json reply = client_->get("/api/cat/rigs?q=" + url_encode(query));
      ui([this, reply]() {
        rigs_.clear();
        rig_models_.clear();
        GtkStringList* list = gtk_string_list_new(nullptr);
        const Json& rows = reply.at("rigs");
        for (std::size_t i = 0; i < rows.length(); ++i) {
          const Json row = rows.at(i);
          const int model = static_cast<int>(std::lround(row.get_num("model")));
          std::string item = std::to_string(model) + " · " + row.get_str("mfg") + " " +
                             row.get_str("name");
          if (item.size() > 46) item = item.substr(0, 46);
          gtk_string_list_append(list, item.c_str());
          rigs_.push_back(row);
          rig_models_.push_back(model);
        }
        gtk_drop_down_set_model(GTK_DROP_DOWN(cat_model_), G_LIST_MODEL(list));
        g_object_unref(list);
        if (!rig_models_.empty()) gtk_drop_down_set_selected(GTK_DROP_DOWN(cat_model_), 0);
      });
    } catch (const std::exception&) {
      // Hamlib may not be installed; the panel already says so via CAT status.
    }
  });
}

void App::toggle_cat() {
  std::string host_port = trim_copy(widget_text(cat_host_));
  if (host_port.empty()) host_port = "127.0.0.1:4532";
  std::string host = host_port;
  int port = 4532;
  const std::size_t colon = host_port.rfind(':');
  if (colon != std::string::npos) {
    host = host_port.substr(0, colon);
    port = std::atoi(host_port.c_str() + colon + 1);
  }
  if (host.empty()) host = "127.0.0.1";
  if (port <= 0) port = 4532;
  const std::string device = trim_copy(widget_text(cat_device_));
  static const int bauds[] = {4800, 9600, 19200, 38400, 57600, 115200};
  const guint baud_index =
      std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(cat_baud_)), 5);
  const long long frequency =
      std::llround(std::atof(widget_text(cat_freq_).c_str()) * 1e6);
  static const char* const modes[] = {"USB", "LSB", "CWU", "CWL", "AM", "FM", "DIGU", "DIGL"};
  const guint mode_index =
      std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(cat_mode_)), 7);
  std::string body = "{\"host\":\"" + json_quote(host) + "\",\"port\":" +
                     std::to_string(port) + ",\"device\":";
  body += device.empty() ? "null" : "\"" + json_quote(device) + "\"";
  body += ",\"baud\":" + std::to_string(bauds[baud_index]);
  if (frequency > 0) body += ",\"freq_hz\":" + std::to_string(frequency);
  body += ",\"mode\":\"" + std::string(modes[mode_index]) + "\"";
  if (gtk_check_button_get_active(GTK_CHECK_BUTTON(cat_manage_))) {
    const guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(cat_model_));
    if (selected != GTK_INVALID_LIST_POSITION && selected < rig_models_.size()) {
      body += ",\"model\":" + std::to_string(rig_models_[selected]);
    }
  }
  body += "}";
  queue([this, body]() {
    try {
      const Json reply = client_->post("/api/cat/connect", body);
      ui([this, reply]() {
        cat_info_ = reply;
        render_cat();
        append_note("CAT via Hamlib: " + reply.get_str("mode", "?") + " on " +
                    fixed(reply.get_num("freq_hz") / 1e6, 6) + " MHz" +
                    (reply.get_bool("rigctld")
                         ? " — rigctld pid " +
                               fixed(reply.get_num("pid"), 0)
                         : " — external rigctld"));
        refresh_now();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("cat: " + message, "bad"); });
    }
  });
}

void App::cat_apply() {
  const long long frequency =
      std::llround(std::atof(widget_text(cat_freq_).c_str()) * 1e6);
  if (frequency <= 0) {
    append_note("put a frequency in MHz first", "warn");
    return;
  }
  static const char* const modes[] = {"USB", "LSB", "CWU", "CWL", "AM", "FM", "DIGU", "DIGL"};
  const guint mode_index =
      std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(cat_mode_)), 7);
  const std::string body = "{\"freq_hz\":" + std::to_string(frequency) + ",\"mode\":\"" +
                           std::string(modes[mode_index]) + "\"}";
  queue([this, body]() {
    try {
      const Json reply = client_->post("/api/cat/set", body);
      ui([this, reply]() {
        cat_info_ = reply;
        render_cat();
        append_note("rig moved to " + fixed(reply.get_num("freq_hz") / 1e6, 6) + " MHz " +
                    reply.get_str("mode", "?"));
        refresh_now();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("cat: " + message, "bad"); });
    }
  });
}

void App::cat_ptt() {
  if (!cat_info_.get_bool("connected")) return;
  const bool on = !cat_info_.get_bool("ptt");
  const std::string body = std::string("{\"ptt\":") + (on ? "true" : "false") + "}";
  queue([this, body, on]() {
    try {
      const Json reply = client_->post("/api/cat/set", body);
      ui([this, reply, on]() {
        cat_info_ = reply;
        set_lamp(on ? "tx" : "rx");
        render_cat();
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("cat: " + message, "bad"); });
    }
  });
}

void App::cat_command() {
  const std::string line = trim_copy(widget_text(cat_raw_));
  if (line.empty()) return;
  const std::string body = "{\"line\":\"" + json_quote(line) + "\"}";
  queue([this, body, line]() {
    try {
      const Json reply = client_->post("/api/cat/command", body);
      ui([this, reply, line]() {
        const Json& rows = reply.at("reply");
        std::string answer;
        for (std::size_t i = 0; i < rows.length(); ++i) {
          if (!answer.empty()) answer += " ";
          answer += json_scalar_text(rows.at(i));
        }
        if (answer.size() > 40) answer = answer.substr(0, 40);
        append_note("cat " + line + " → " + (answer.empty() ? "ok" : answer));
        if (reply.at("status").type == Json::Type::Object) {
          cat_info_ = reply.at("status");
          render_cat();
        }
      });
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note("cat: " + message, "bad"); });
    }
  });
}

// -------------------------------------------------------------------- send
void App::send_message(const std::string& text) {
  const std::string message = trim_copy(text);
  if (message.empty() || busy_) return;
  if (auto_) {
    pick_auto(true);
    render_levels();
  }
  const Rung* mode = current_mode();
  const int level = mode_index();
  const double threshold = mode == nullptr ? 0.0 : mode->thr;

  if (radio_connected_ && radio_air_) {
    set_widget_text(message_, "");
    radio_transmit(message);
    return;
  }

  double snr = snr_;
  if (qsb_) {
    static std::mt19937 generator(std::random_device{}());
    std::uniform_real_distribution<double> fade(-1.5, 1.5);
    snr = std::clamp(snr + fade(generator), -14.0, 30.0);
  }
  const std::string profile = profile_;
  const std::string path = path_;
  set_busy(true);
  set_widget_text(message_, "");
  append_message("tx", message,
                 level_text(level) + " · " +
                     fixed(mode == nullptr ? 0.0 : mode->bps, 0) + " bps · " +
                     db_text(snr) + " dB");
  set_lamp("tx");

  queue([this, profile, level, message, snr, path, threshold]() {
    const std::string body =
        "{\"profile\":\"" + json_quote(profile) + "\",\"mcs\":" + std::to_string(level) +
        ",\"text\":\"" + json_quote(message) + "\",\"snr\":" + fixed(snr, 2) +
        ",\"channel\":\"" + json_quote(path) + "\",\"cfo\":0,\"looks\":1}";
    try {
      const Json reply = client_->post("/api/decode", body);
      ui([this, reply, snr, level, threshold]() {
        const Json& attempts = reply.at("attempts");
        if (attempts.length() == 0) {
          append_note("no attempt in the reply", "bad");
          set_busy(false);
          set_lamp("rx");
          sync_status();
          return;
        }
        auto rank = [](const Json& attempt) {
          const Json& blocks = attempt.at("blocks_ok");
          bool all = blocks.length() > 0;
          for (std::size_t i = 0; i < blocks.length(); ++i) {
            if (!(blocks.at(i).type == Json::Type::Bool && blocks.at(i).boolean)) all = false;
          }
          return (attempt.get_bool("match") ? 4 : 0) + (all ? 2 : 0) +
                 (attempt.get_bool("header_ok") ? 1 : 0);
        };
        const Json* best = &attempts.at(0);
        int best_rank = rank(*best);
        for (std::size_t i = 1; i < attempts.length(); ++i) {
          const int candidate = rank(attempts.at(i));
          if (candidate > best_rank) {
            best = &attempts.at(i);
            best_rank = candidate;
          }
        }
        const Json& blocks = best->at("blocks_ok");
        int ok_blocks = 0;
        for (std::size_t i = 0; i < blocks.length(); ++i) {
          if (blocks.at(i).type == Json::Type::Bool && blocks.at(i).boolean) ++ok_blocks;
        }
        have_last_ = best->get_bool("header_ok");
        last_db_ = best->get_num("reported_snr");
        take_burst(reply.at("waterfall"));

        const std::string level_name = level_text(level);
        if (best->get_bool("match")) {
          append_message("rx", best->get_str("decoded"),
                         reply.at("sent").get_str("label", "burst") + " · " +
                             std::to_string(ok_blocks) + "/" +
                             std::to_string(blocks.length()) + " blocks · " +
                             db_text(best->get_num("reported_snr")) + " dB");
          append_note("burst decoded in " + fixed(reply.get_num("elapsed_s"), 2) + " s · " +
                      fixed(reply.at("timing").get_num("total_s"), 2) + " s of airtime");
        } else if (best->get_bool("header_ok")) {
          append_note("burst corrupted — " + std::to_string(ok_blocks) + "/" +
                          std::to_string(blocks.length()) + " blocks recovered at " +
                          db_text(snr) + " dB · " + level_name + " needs " +
                          db_text(threshold) + " dB",
                      "warn");
        } else {
          append_note("no frame — header lost at " + db_text(snr) + " dB · " + level_name +
                          " needs " + db_text(threshold) + " dB",
                      "bad");
        }
        gtk_label_set_text(GTK_LABEL(st_snr_),
                           (have_last_ ? db_text(last_db_) + " dB" : std::string("—")).c_str());
        gtk_label_set_text(
            GTK_LABEL(st_burst_),
            (best->get_bool("header_ok")
                 ? std::to_string(ok_blocks) + "/" + std::to_string(blocks.length())
                 : std::string("lost"))
                .c_str());
        gtk_label_set_text(GTK_LABEL(st_air_),
                           (fixed(reply.at("timing").get_num("total_s"), 2) + " s").c_str());
        set_meter(have_last_ ? last_db_ : snr);
        if (auto_) {
          pick_auto(true);
          render_levels();
        }
        set_busy(false);
        set_lamp("rx");
        sync_status();
        gtk_widget_grab_focus(message_);
      });
    } catch (const std::exception& e) {
      const std::string error = e.what();
      ui([this, error]() {
        append_note(error, "bad");
        set_busy(false);
        set_lamp("rx");
        sync_status();
      });
    }
  });
}

// ----------------------------------------------------------------- threads
void App::refresh_now() {
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    wake_ = true;
  }
  wake_cv_.notify_all();
}

void App::queue(std::function<void()> task) {
  {
    std::lock_guard<std::mutex> lock(action_mutex_);
    if (actions_stop_) return;
    actions_.push_back(std::move(task));
  }
  action_cv_.notify_one();
}

void App::ui(std::function<void()> task) {
  g_idle_add(
      +[](gpointer data) -> gboolean {
        auto* fn = static_cast<std::function<void()>*>(data);
        (*fn)();
        delete fn;
        return G_SOURCE_REMOVE;
      },
      new std::function<void()>(std::move(task)));
}

void App::action_loop() {
  for (;;) {
    std::function<void()> task;
    {
      std::unique_lock<std::mutex> lock(action_mutex_);
      action_cv_.wait(lock, [this]() { return actions_stop_ || !actions_.empty(); });
      if (actions_stop_ && actions_.empty()) return;
      task = std::move(actions_.front());
      actions_.pop_front();
    }
    try {
      task();
    } catch (const std::exception& e) {
      const std::string message = e.what();
      ui([this, message]() { append_note(message, "bad"); });
    } catch (...) {
      ui([this]() { append_note("an action failed", "bad"); });
    }
  }
}

void App::start_actions() {
  actions_stop_ = false;
  action_thread_ = std::thread([this]() { action_loop(); });
}

void App::stop_actions() {
  {
    std::lock_guard<std::mutex> lock(action_mutex_);
    actions_stop_ = true;
  }
  action_cv_.notify_all();
  if (action_thread_.joinable()) action_thread_.join();
}

void App::start_poll() {
  stop_ = false;
  poll_thread_ = std::thread([this]() { poll_loop(); });
}

void App::stop_poll() {
  stop_ = true;
  wake_cv_.notify_all();
  if (poll_thread_.joinable()) poll_thread_.join();
}

void App::poll_loop() {
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(state_mutex_);
      if (stop_) return;
    }
    Status next;
    try {
      next = fetch_status(*client_);
    } catch (const std::exception& e) {
      next.error = e.what();
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      snapshot_ = std::move(next);
      has_snapshot_ = true;
    }
    std::unique_lock<std::mutex> lock(state_mutex_);
    wake_cv_.wait_for(lock, std::chrono::milliseconds(750),
                      [this]() { return stop_ || wake_; });
    wake_ = false;
    if (stop_) return;
  }
}

void App::tick() {
  Status next;
  bool fresh = false;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (has_snapshot_) {
      next = snapshot_;
      has_snapshot_ = false;
      fresh = true;
    }
  }
  if (!fresh) return;
  last_ = std::move(next);
  render(last_);
}

bool App::take_screenshot(const std::string& path) {
  const int width = gtk_widget_get_width(window_);
  const int height = gtk_widget_get_height(window_);
  if (width <= 0 || height <= 0) return false;

  GdkPaintable* paintable = gtk_widget_paintable_new(window_);
  GtkSnapshot* snapshot = gtk_snapshot_new();
  gdk_paintable_snapshot(paintable, snapshot, width, height);
  GskRenderNode* node = gtk_snapshot_free_to_node(snapshot);
  g_object_unref(paintable);
  if (node == nullptr) return false;

  cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t* cr = cairo_create(surface);
  gsk_render_node_draw(node, cr);
  cairo_destroy(cr);
  gsk_render_node_unref(node);
  cairo_surface_flush(surface);
  const cairo_status_t status = cairo_surface_write_to_png(surface, path.c_str());
  cairo_surface_destroy(surface);
  return status == CAIRO_STATUS_SUCCESS;
}

void App::quit() {
  if (loop_ != nullptr) g_main_loop_quit(loop_);
}





