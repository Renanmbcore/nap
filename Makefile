CXX      := g++
CXXFLAGS := -std=c++23 -O2 -Wall -Wextra -Isrc
LDFLAGS  := -lsystemd

PREFIX   := /usr/local
BINDIR   := $(PREFIX)/bin
TARGET   := nap

SRCDIR   := src
BUILDDIR := build

SRCS     := $(SRCDIR)/main.cpp \
			$(SRCDIR)/help.cpp \
			$(SRCDIR)/logger.cpp \
            $(SRCDIR)/time_util.cpp \
            $(SRCDIR)/dbus_suspend.cpp \
            $(SRCDIR)/rtc_wake.cpp \
            $(SRCDIR)/suspend_sched.cpp \
            $(SRCDIR)/timezone_manager.cpp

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

uninstall:
	@rm -f $(DESTDIR)$(BINDIR)/$(TARGET)
	@echo "Uninstalled $(TARGET) from $(DESTDIR)$(BINDIR)/$(TARGET)"

clean:
	@rm -rf $(BUILDDIR)
	@echo "Cleaned build artifacts"
