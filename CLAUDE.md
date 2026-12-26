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

Project defaults live in `sdkconfig.defaults` (flash size 4 MB, log level Info, maximum log level Debug). They only apply to options not yet in `sdkconfig`: after changing the defaults, delete `sdkconfig` and rebuild to regenerate it. Settings that must be reproducible go into `sdkconfig.defaults`, not only into menuconfig.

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
- Init enables the bus clock and resets the peripheral once (`s_initialized` guard). Timer clock source is APB; its frequency is read at `pwm_led_tmr_config` time via `esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_APB, ...)` (no hardcoded 80 MHz). Power management / DFS must stay off (no PM lock taken). Config functions do all side-effect-free checks before touching registers.
- Pins are claimed with `io_claim_pin(pin, IO_OWNER_PWM_LED)` (never `io_cfg`) and routed with `gpio_matrix_output()`.
- Private per-channel state table `s_chnl_state[mode][chnl] = {pin, timer}` (in `pwm_led.c`, `pin == GPIO_NUM_NC` = unconfigured), written only after successful routing. It rejects pins shared between channels; `pwm_led_set_duty` and `pwm_led_chnl_deconfig` require the caller's pin and timer to match it (`ESP_ERR_INVALID_STATE` otherwise). `pwm_led_chnl_config` validates hpoint against the caller's (new) timer.
- `pwm_led_set_duty` writes duty + duty_start (+ `ls_channel_update` in low-speed mode); duty range is [0, 2^duty_res] of the channel's bound timer.
- `pwm_led_chnl_deconfig` stops the channel (idle level LOW, signal output off), releases the pin to `io` and clears the table entry; the timer keeps running.
- Hardware test: temporary self-test in `main.cpp` (io + PWM checks, runs at every boot, `mcu_init` failure stops `app_main`), output on COM6. Stays until a proper test setup exists.

## Conventions

- Commit messages: [Conventional Commits](https://www.conventionalcommits.org/en/v1.0.0/) (`feat:`, `fix:`, `docs:` …).
- Workflow per change: feature branch → build → flash & test on target → static analysis → format (clang-format) → commit → push → PR → squash merge (WIP commits used to sync between machines are allowed on feature branches).

### Error handling and logging
Uses ESP-IDF's `esp_log.h` and `esp_check.h` directly (no own wrapper component). IDF style: drivers log their errors.
- One `static const char *TAG = "<component>";` per file, lowercase component name (`"io"`, `"pwm_led"`, `"main"`). The tag is also the key for `esp_log_level_set()`.
- Caller errors (bad argument, wrong state): `ESP_RETURN_ON_FALSE(<condition that must be true>, ESP_ERR_..., TAG, "...")`. Write the positive condition, never a negated old `if`.
- Errors from called functions: store the result in `err`, then `ESP_RETURN_ON_ERROR(err, TAG, "...: %s", esp_err_to_name(err))`. `err` always holds the callee's result, also when it is written inside a critical section and checked after it.
- Cleanup paths: `ESP_GOTO_ON_ERROR` / `ESP_GOTO_ON_FALSE` with a local `esp_err_t ret = ESP_OK;` (the macro writes the hard-coded name `ret`); `fail:` cleans up and `return ret;`. Every jump to `fail:` must go through one of these macros, a plain `goto fail` would return `ESP_OK`. Don't log again at `fail:`, the macro already did.
- `assert()` only for internal invariants a caller cannot trigger (e.g. timer resolution of an already configured channel). Anything a caller can cause returns an error code.
- `ESP_ERROR_CHECK()` (aborts) only in application code for must-succeed init, never in drivers.
- Levels: `E` failures, `W` recoverable/odd, `I` milestones (sparingly), `D` computed details (clock, divider, resolution).
- Messages: no trailing `\n` (ESP_LOG adds it); the macros already prefix function and line, so say *what* failed and include the values. Format strings are **not** type-checked by the compiler here: count arguments, use `esp_err_to_name()` for `%s`, cast to `uint32_t` for `%lu`.
- Never log in an ISR (use the `*_ISR` macro variants or `ESP_DRAM_LOGx` if unavoidable) or inside `portENTER_CRITICAL` (log before or after).
- `.clang-tidy` allows `esp_err_t` in `misc-const-correctness` because the esp_check macros declare a non-const `err_rc_`.
- The temporary self-test output in `main.cpp` (`check()`) stays on `printf` until the test setup replaces it.
