# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project

WET_MY_LAWN (WML): ESP32-based irrigation controller (solenoid valves via relays, later weather data and rain/soil-moisture sensors, per-zone irrigation duration calculation). Early stage: currently only low-level drivers plus a demo `app_main`.

Hardware: off-the-shelf eval board "LC-Relay-ESP-32-4R-A2" (ESP32-32E N4, 4x SRD-05VDC-SL-C relays), programmed via ESP-Prog. Fritzing file in `docs/hardware/`. Relay pins: RLY1..4 = GPIO 32, 33, 25, 26.

## Build / flash

ESP-IDF **v6.1**, target `esp32` (local install `C:\esp\v6.1\esp-idf`; a devcontainer based on `espressif/idf` exists in `.devcontainer/`). Run from an ESP-IDF-enabled shell. A plain PowerShell has no `idf.py`; load the environment first in the same command (the `export.ps1` in the IDF folder does **not** work here, its Python venv is missing):

```
. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1
idf.py build
idf.py -p COM6 flash monitor   # ESP-Prog: COM6 = program/UART0 console, COM5 = JTAG
idf.py menuconfig          # sdkconfig is gitignored
```

Flashing: the ESP-Prog's auto-reset into download mode does not work on this board. Hold IO0 manually during `flash`; a reset/error message at the end of flashing is expected. Serial console (printf, UART0 on GPIO 1/3) is readable on COM6; opening the port resets the board. From a non-TTY shell read it with pyserial instead of `idf.py monitor`.

Debugging: OpenOCD with `interface/ftdi/esp_ftdi.cfg` + `target/esp32.cfg` (ESP-Prog JTAG).

Formatting: `python tools/format.py` (or `--check`) runs clang-format from esp-clang (v21, on PATH in the IDF shell) with the root `.clang-format` (ESP-IDF-like: 4 spaces, 120 cols, function braces on own line, `InsertBraces`). Outside the IDF shell the msys clang-format 23 may be found first; use the IDF shell so versions match VS Code.

Static analysis: `python tools/static_check.py [files]` runs clang-tidy (esp-clang) with the root `.clang-tidy`. It configures a separate `build_clang/` with `IDF_TOOLCHAIN=clang` and a private sdkconfig copy (`-D SDKCONFIG=build_clang/sdkconfig`): never configure clang against the root sdkconfig, it flips `CONFIG_IDF_TOOLCHAIN` for the GCC build. `idf.py clang-check` hangs on Windows (pyclang pipes stderr of `idf.py reconfigure` without reading it; IDF's CMake warnings fill the pipe), so don't use it.

No tests or memory-footprint tooling exist yet (README sections are `_Todo_`).

## Architecture

- `main/main.cpp` is **C++**; `app_main` must be `extern "C"`. All components are C and wrap their headers in `extern "C"` guards.
- Each driver is an ESP-IDF component in `components/<name>/` (`<name>.c`, `include/<name>.h`, `CMakeLists.txt` with `idf_component_register`). New components must be added to `PRIV_REQUIRES` in `main/CMakeLists.txt`.
- Public API prefix = component name (`io_*`, `led_pwm_*`), types use suffixes `_s` (struct) / `_e` (enum), functions return `esp_err_t`.

### `io` component (GPIO wrapper)
- Pins are described by `io_config_s` and passed by pointer to every call.
- Reserved-pin masks in `io.h` (strapping, UART, SPI flash, JTAG, input-only 34–39) guard `io_init()` / `io_cfg()`. `ESP32_WROOM` define selects the SPI-flash mask variant.
- Interrupts: does **not** use `gpio_install_isr_service`. A single global IRAM ISR (`gpio_isr_register`) reads `GPIO.status`/`status1` directly and pushes the pin number into a **per-pin FreeRTOS queue**. Pins with interrupts must be set up via `io_configure_pin_interrupt()` (creates the queue), not plain `io_cfg()`. Tasks consume events with `io_wait_for_event()`.
- Known limitations (documented in code): level-triggered interrupts not handled correctly; deconfiguring a pin while a task blocks on its queue is UB; ISR is never unregistered.

### `pwm_led` component (LEDC)
- Deliberately uses **only the LEDC HAL/LL layer** (`hal/ledc_hal.h`, `hal/ledc_ll.h`, `PERIPH_RCC_ATOMIC`), not the `driver/ledc.h` driver API. Keep it that way.
- Init enables the bus clock and resets the peripheral once (`s_initialized` guard); clock source APB (80 MHz).
- Pins are claimed with `io_claim_pin(pin, IO_OWNER_PWM_LED)` (never `io_cfg`) and routed with `gpio_matrix_output()`; a per-channel pin table `s_chnl_pin` rejects pins shared between channels. `pwm_led_set_duty` writes duty + duty_start (+ `ls_channel_update` in low-speed mode); duty range is [0, 2^duty_res].
- Hardware test: temporary self-test in `main.cpp` (io + PWM checks), output on COM6.

## Conventions

- Commit messages: [Conventional Commits](https://www.conventionalcommits.org/en/v1.0.0/) (`feat:`, `fix:`, `docs:` …).
- Workflow per change: feature branch → build → flash & test on target → static analysis → format (clang-format) → commit → push → PR → merge.
