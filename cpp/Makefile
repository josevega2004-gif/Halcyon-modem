CXX ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Iinclude
# Every binary can say what built it (--version): the git describe goes in at
# compile time so a field capture or a bug report names the exact code.  Falls
# back to "unknown" outside a git checkout.
VERSION := $(shell git -C .. describe --tags --always --dirty 2>/dev/null || echo unknown)
# Single-quoted so the double quotes survive the shell and reach the compiler.
CXXFLAGS += -DHALCYON_VERSION='"$(VERSION)"'
BUILD := build
BIN := $(BUILD)/halcyon-modem
TUI := $(BUILD)/halcyon-tui
GUI := $(BUILD)/halcyon-gui
GTK := $(BUILD)/halcyon-gtk
STATION := $(BUILD)/halcyon-station
STGUI := $(BUILD)/halcyon-station-gui
QT_CFLAGS := $(shell pkg-config --cflags Qt6Widgets Qt6Network 2>/dev/null)
QT_LIBS := $(shell pkg-config --libs Qt6Widgets Qt6Network 2>/dev/null)
GTK_CFLAGS := $(shell pkg-config --cflags gtk4 2>/dev/null)
GTK_LIBS := $(shell pkg-config --libs gtk4 2>/dev/null)

.PHONY: all clean selftest tables tui gui gtk station station-gui

all: $(BIN) $(TUI)

$(BIN): src/halcyon.cpp src/main.cpp include/halcyon.hpp include/halcyon_tables.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ src/halcyon.cpp src/main.cpp

# A terminal front end for the Python console: no browser, no third-party
# dependency, just the loopback API.
$(TUI): src/tui.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ src/tui.cpp

tui: $(TUI)

# A Qt 6 window for the same console.  Qt is optional: only this target needs
# it, so `make` and `make selftest` still build on a box without Qt.
$(GUI): src/gui.cpp | $(BUILD)
	@test -n "$(QT_LIBS)" || { echo "Qt 6 Widgets/Network not found (install qt6-base-dev)" >&2; exit 1; }
	$(CXX) $(CXXFLAGS) $(QT_CFLAGS) -fPIC -o $@ src/gui.cpp $(QT_LIBS)

gui: $(GUI)

# The operator station as a GTK 4 window; the Qt GUI above is the compact
# alternative.  Like the Qt target this is optional: plain `make` and
# `make selftest` do not need GTK.
$(GTK): src/gtk.cpp src/gtk_window.inc | $(BUILD)
	@test -n "$(GTK_LIBS)" || { echo "GTK 4 not found (install libgtk-4-dev)" >&2; exit 1; }
	$(CXX) $(CXXFLAGS) $(GTK_CFLAGS) -o $@ src/gtk.cpp $(GTK_LIBS)

gtk: $(GTK)

# The self-contained station: the modem, ALSA audio and PTT in one binary.
# No Python console, no browser.  Needs the ALSA headers (libasound2-dev).
$(STATION): src/station.cpp src/halcyon.cpp include/halcyon.hpp include/halcyon_tables.hpp include/station_engine.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ src/station.cpp src/halcyon.cpp -lasound

station: $(STATION)

# The self-contained station window: the same engine as halcyon-station plus
# the web console's look.  Qt is optional, like the gui target above.
$(STGUI): src/station_gui.cpp src/halcyon.cpp include/halcyon.hpp include/halcyon_tables.hpp include/station_engine.hpp | $(BUILD)
	@test -n "$(QT_LIBS)" || { echo "Qt 6 Widgets/Network not found (install qt6-base-dev)" >&2; exit 1; }
	$(CXX) $(CXXFLAGS) $(QT_CFLAGS) -fPIC -o $@ src/station_gui.cpp src/halcyon.cpp $(QT_LIBS) -lasound

station-gui: $(STGUI)

$(BUILD):
	mkdir -p $(BUILD)

selftest: $(BIN)
	./$(BIN) selftest

# Regenerate the shared tables and golden vectors from the Python modem.
tables:
	cd .. && PYTHONPATH=. python3 tools/dump_cpp_data.py

clean:
	rm -rf $(BUILD)
