CXX      := g++
CXXFLAGS := -std=c++23 -O2 -Wall -Wextra -Isrc
LDFLAGS  := -lsystemd

PREFIX   := /usr/local
BINDIR   := $(PREFIX)/bin
TARGET   := nap
SERVICE  := nap-wake-guard.service
UNITDIR  := /etc/systemd/system
WAKESTATE := /var/lib/nap/wake.state
WAKEALARM := /sys/class/rtc/rtc0/wakealarm

SRCDIR   := src
BUILDDIR := build

SRCS     := $(SRCDIR)/main.cpp \
            $(SRCDIR)/commands.cpp \
            $(SRCDIR)/console.cpp \
            $(SRCDIR)/scheduler.cpp \
            $(SRCDIR)/utils.cpp \
            $(SRCDIR)/notifier.cpp \
            $(SRCDIR)/wake_guard.cpp

OBJS     := $(patsubst $(SRCDIR)/%.cpp,$(BUILDDIR)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

.PHONY: all clean install uninstall

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $@ $(LDFLAGS)

$(BUILDDIR)/%.o: $(SRCDIR)/%.cpp
	@mkdir -p $(BUILDDIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

-include $(DEPS)

install: $(TARGET)
	@install -d $(DESTDIR)$(BINDIR)
	@install -m 0755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	@echo "Installed $(TARGET) to $(DESTDIR)$(BINDIR)/$(TARGET)"

# Removes the service, the scheduled jobs and nap's pending wake alarm, then the binary.
# All of these are created at run time, so staged (DESTDIR) trees only lose the binary.
uninstall:
	@if [ -z "$(DESTDIR)" ] && [ -f "$(UNITDIR)/$(SERVICE)" ]; then \
		systemctl disable --now $(SERVICE) || echo "Warning: could not stop $(SERVICE)"; \
		rm -f "$(UNITDIR)/$(SERVICE)" || exit 1; \
		systemctl daemon-reload || echo "Warning: systemctl daemon-reload failed"; \
		echo "Removed $(SERVICE)"; \
	fi
	@if [ -z "$(DESTDIR)" ] && crontab -l 2>/dev/null | grep -q '^# BEGIN NAP '; then \
		"$(BINDIR)/$(TARGET)" cancel all --yes; \
		if crontab -l 2>/dev/null | grep -q '^# BEGIN NAP '; then \
			echo "Error: scheduled jobs remain, so the binary was kept."; exit 1; \
		fi; \
	fi
	@if [ -z "$(DESTDIR)" ] && [ -f "$(WAKESTATE)" ]; then \
		echo 0 > "$(WAKEALARM)" || echo "Warning: could not clear the RTC wake alarm"; \
		rm -f "$(WAKESTATE)" || exit 1; \
	fi
	@rm -f $(DESTDIR)$(BINDIR)/$(TARGET)
	@echo "Uninstalled $(TARGET) from $(DESTDIR)$(BINDIR)/$(TARGET)"

clean:
	@rm -rf $(BUILDDIR)
	@echo "Cleaned build artifacts"
