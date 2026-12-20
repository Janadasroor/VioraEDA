# Extension API Reference

> **Note:** FluxScript and `flux_runner` have been removed from VioraEDA (the `Janadasroor/fluxscript` repository is archived). Extensions should now be written in **Python** (`python/vspice`) or as **native C++ plugins** (`QPluginLoader`).

## Extension Layout

Extensions live in:
- **Linux:** `~/.config/VioraEDA/extensions/<id>/`
- **macOS:** `~/Library/Application Support/VioraEDA/extensions/<id>/`
- **Windows:** `%APPDATA%\VioraEDA\extensions\<id>\`

```text
<id>/
├── manifest.json
└── main.py
```

## `manifest.json` Schema

```json
{
  "id": "my-ext",
  "name": "My Extension",
  "version": "1.0.0",
  "author": "You",
  "description": "What it does",
  "main": "main.py",
  "hooks": {
    "onActivate": "init_ext",
    "onDeactivate": "cleanup"
  },
  "menu": [
    {"path": "My Extension", "action": "show_info"}
  ],
  "contexts": [
    {"componentType": "R", "action": "on_resistor_click"}
  ]
}
```

See [`demo_extension/`](../demo_extension/) for a working `manifest.json` + `main.py` example.

## Python Automation API (`python/vspice`)

Use the built-in Python modules for automation, simulation, and GUI control:

- `vspice.ui` — connect to a running VioraEDA instance (`connect()`, `get_schematic_context()`, `show_message()`, `add_menu_item()`, `open_schematic()`, `load_simulation_results()`).
- `vspice.v_api` — run simulations and query waveforms (`run()`, `get_signal()`, `list_signals()`, `fft()`).
- `vspice.mcp` — Model Context Protocol integration for AI assistants.

See [`python/automation/block_shaper.py`](../python/automation/block_shaper.py) for an example.

## Behavioral & Real-Time Blocks

Instead of FluxScript JIT blocks, use:

1. **Native SPICE `B`-sources** for analog expressions, comparators, power calculators, and PWM generators (see [`python/templates/`](../python/templates/) and `examples/*.cir`).
2. **SystemVerilog (`.sv`) / XSPICE** via `SlangManager` + `TrampolineManager` (registered through `JITContextManager::registerInterpreterFunc()` into `VioMATRIXC`'s `viospice_jit`).
3. **AVR MCU Firmware** via `VioAVR` co-simulation (`d_cosim`).

## Native C++ Plugins

For deep editor or solver integration, build a shared library (`.so` / `.dll` / `.dylib`) implementing the plugin interface in [`include/flux/core/interfaces/flux_plugin.h`](../include/flux/core/interfaces/flux_plugin.h).
