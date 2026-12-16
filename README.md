# nap

A lightweight CLI utility for scheduling suspend on Linux based on shutdown command.

> [!NOTE]
> **Systemd Requirement:** `nap` only works on systemd-based Linux distributions. It relies on `libsystemd` (`sd-bus`) to communicate with `systemd-logind` (`org.freedesktop.login1`) over D-Bus and will not function on non-systemd init systems (such as OpenRC, runit, or SysVinit).

## Features

- **Flexible time formats**: Schedule suspend immediately (`now`), after a relative delay (`30`, `+30`, `30m`, `90s`, `2h`), or at a specific 24-hour clock time (`23:30`, rolling to the next day if the time has already passed).
- **Non-blocking background timer**: Tracks if there is any other timer settled.
- **Single-instance state tracking**: Stores the active daemon PID and target timestamp in `/tmp/nap.state` to prevent duplicate schedules and support status checks and cancellation.

## Usage

```bash
# Suspend immediately
nap now

# Suspend in 30 minutes (bare numbers default to minutes)
nap 30
nap +30m

# Suspend in 90 seconds or 2 hours
nap 90s
nap 2h

# Suspend at a specific 24-hour local time
nap 23:30

# Suspend in 1 minute and wake 30 seconds after the PC enters sleep
nap +1m --wake +30s

# Suspend immediately and wake at 07:00
nap now --wake 07:00

# Check remaining time and active daemon PID
nap -s

# Cancel a scheduled suspend
nap -c

# Show help
nap -h
```

## Installing from a Release Binary

If you downloaded a prebuilt `nap` binary from the Releases page:

```bash
# System-wide installation
sudo install -d /usr/local/bin
sudo install -m 0755 ./nap /usr/local/bin/nap

# Or user-local installation (ensure ~/.local/bin is in your $PATH)
install -d "$HOME/.local/bin"
install -m 0755 ./nap "$HOME/.local/bin/nap"
```

## How to Build

### Dependencies

- C++17-compatible compiler (`g++` or `clang++`)
- `make`
- `libsystemd` development headers:
  - **Fedora / RHEL**: `sudo dnf install g++ make systemd-devel`
  - **Debian / Ubuntu**: `sudo apt install g++ make libsystemd-dev`
  - **Arch Linux**: `sudo pacman -S gcc make systemd`

### Build & Install

```bash
# Compile the binary
make

# Install to /usr/local/bin/nap (or override PREFIX, e.g., make install PREFIX="$HOME/.local")
sudo make install
```

### Clean & Uninstall

```bash
# Remove build artifacts
make clean

# Remove the installed binary
sudo make uninstall
```
