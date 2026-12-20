# VioraEDA 

**VioraEDA** is a high-performance, open-source SPICE-class circuit simulator with a modern, interactive schematic editor. Designed for speed and visual excellence, it bridges the gap between traditional simulation engines and modern user interfaces.


## Key Features

- **High-Performance Simulation**: Native Sparse LU solver and Verilog-A JIT compilation for lightning-fast analysis.
- **Modern Interactive UI**: A stunning, hardware-accelerated schematic editor with smooth animations and professional aesthetics.
- **Real-Time Oscilloscope**: Integrated CRT-style analog oscilloscope for live signal visualization.
- **Automatic Probing**: LTspice-inspired hover-probing system for effortless voltage measurements.
- **Gemini AI Co-Pilot**: Integrated AI assistant to help you debug ERC violations and generate SPICE/Python scripts.
- **Hierarchical Design**: Full support for `.SUBCKT` expansion and complex hierarchical schematics.
- **Virtual Instruments**: A full suite of virtual tools including Logic Analyzers, Voltmeters, Ammeters, and Wattmeters.
- **ML Dataset API**: Local HTTP API for batch simulation and rich JSONL dataset export for AI training workflows.
- **OTA (Operational Transconductance Amplifier) Support**: Full LTspice OTA compatibility with automatic ngspice translation, including configurable transconductance (gm), output resistance (Rout), output capacitance (Cout), and current limiting.

## Development Status

**VioraEDA is under active development.** This project is currently being developed and tested on **Ubuntu Linux**. While the core simulation engine, schematic editor, and PCB layout tools are functional, additional work is required to achieve feature completeness and production readiness. Contributions and feedback are welcome.

## Project Vision

The long-term goal of VioraEDA is to provide a fully AI-integrated electronic design platform. Planned capabilities include:

- **AI-Assisted Circuit Design**: Natural language input for circuit creation and modification. Users describe the desired functionality, and the system generates complete schematics.
- **AI-Powered Logic Circuit Synthesis**: Automated generation of digital logic circuits from behavioral specifications, truth tables, or high-level descriptions.
- **Intelligent Design Review**: Automated analysis of circuit correctness, performance bottlenecks, and design optimization suggestions.
- **Conversational Debugging**: Interactive AI assistant that identifies simulation errors, suggests fixes, and explains circuit behavior in plain language.
- **Automated Component Selection**: AI-driven recommendation of component values and part numbers based on design requirements and availability.

These features are planned for future releases. The current AI integration (Gemini Co-Pilot) provides a foundation for this roadmap.

## Tech Stack

- **Core**: C++20 / Qt6
- **Graphics**: Qt Graphics View Framework
- **Sim Engine**: Custom Sparse LU Solver / ngspice compatible
- **AI**: Google Gemini API Integration

## Getting Started

### Prerequisites

**Required:**

- **Qt 6.10+** (recommended; 6.5+ minimum) — components required:
  `Widgets PrintSupport Sql OpenGLWidgets Charts Svg Network Multimedia Concurrent Test Qml Quick QuickWidgets`
- **CMake 3.25+**
- **C++20 Compiler** (GCC 10+, Clang 12+, or MSVC 2019+)
- **Python 3.10+** (for extensions, automation, ML dataset API, Gemini AI co-pilot, and MCP server)
- **libcurl** (for online plugin catalog / HTTP utilities)

**Tested in CI on Ubuntu 24.04, macOS 15 (ARM64), and Windows (MSYS2 UCRT64):**

| Distro | Command |
|--------|---------|
| Ubuntu 24.04+ | `sudo apt install build-essential cmake qt6-base-dev qt6-charts-dev qt6-svg-dev qt6-tools-dev qt6-l10n-tools libgl1-mesa-dev libcurl4-openssl-dev python3 python3-pip` |
| Fedora 40+ | `sudo dnf install cmake gcc-c++ qt6-qtbase-devel qt6-qtcharts-devel qt6-qtsvg-devel libcurl-devel python3` |
| Arch Linux | `sudo pacman -S base-devel cmake qt6-base qt6-charts qt6-svg curl python3` |

### Installation

The build automatically fetches **VioMATRIXC** (ngspice fork), **VioAVR** (AVR co-simulation), and other pinned dependencies via CMake `FetchContent` / prebuilt archives (see `deps.lock`).

1. **Clone the repository**:
   ```bash
   git clone https://github.com/Janadasroor/VioraEDA.git
   cd VioraEDA
   ```

2. **Configure and build**:
   ```bash
   cmake -B build
   cmake --build build -j$(nproc)
   ```

3. **Run the application**:
   ```bash
   ./build/VioraEDA
   ```

## Workflow

1. **Draw**: Build your circuit using the extensive component library.
2. **Probing**: Place probes or simply hover over wires while simulating to see real-time waveforms.
3. **Analyze**: Use the integrated oscilloscope and measurement tools to verify your design.
4. **Automate & Extend**: Write Python scripts via `python/vspice`, behavioral SPICE `B`-sources (`python/templates/*.cir`), SystemVerilog RTL blocks (`Slang`), or AVR firmware co-simulation (`VioAVR`).

## Extensions

VioraEDA supports two extension paths (FluxScript has been removed):

- **Python Extensions** — automation scripts, calculators, and AI/MCP integrations using `python/vspice` (`main.py`).
- **Native Plugins** — C++ shared libraries (`.so` / `.dll` / `.dylib`) loaded via `QPluginLoader` for deeper integration.

### Quick Start — Python Extension

Extensions live in `~/.config/VioraEDA/extensions/` (Linux),
`~/Library/Application Support/VioraEDA/extensions/` (macOS),
or `%APPDATA%\VioraEDA\extensions\` (Windows).

See [`demo_extension/`](demo_extension/) for a minimal `manifest.json` + `main.py` example, and [`docs/EXTENSION_API.md`](docs/EXTENSION_API.md) for the extension manifest and migration notes.

### Behavioral & Smart-Block Examples

```
python/templates/
├── logic_shaper.cir               ← Native SPICE B-source summing block
├── pid_controller.cir             ← Proportional controller B-source
├── power_calculator.cir           ← Instantaneous power B-source
├── pwm_generator.cir              ← Duty-cycle PWM B-source
├── signal_differencer.cir         ← Signal differencer B-source
└── state_machine.cir              ← Comparator B-source

examples/
├── simple_jit.cir                 ← 1 kHz sine B-source
├── smart_signal_template.cir      ← 50 Hz sine B-source
├── jit_pwm_controller.cir         ← 100 kHz clamped PWM B-source
└── adevice_latch.cir              ← Native XSPICE d_dlatch
```

### Extension Manager

The **Extensions** dialog (Project Manager → Extensions) manages installed extensions and native plugins, including enable/disable, reload with file watcher auto-reload, and an online plugin catalog.

## ML Dataset API

VioSpice now includes a Python HTTP API for ML-oriented simulation pipelines. It can run single jobs or large concurrent batches and emit dataset records containing netlists, waveforms, stats, measures, and custom labels.

```bash
python3 python/scripts/ml_dataset_api.py --port 8787
```

Documentation: [docs/developer/ML_DATASET_API.md](docs/developer/ML_DATASET_API.md)

ML engineer guide: [docs/developer/ML_ENGINEER_GUIDE.md](docs/developer/ML_ENGINEER_GUIDE.md)
Examples: [examples/ml_api/README.md](examples/ml_api/README.md)

## AI Integration (MCP)

**VioraEDA-MCP** is the official high-performance Model Context Protocol (MCP) server for VioraEDA. it provides AI assistants (like Claude, Gemini, and Cursor) with direct access to circuit design tools, simulation engines, and visual rendering.

- **Fast & Portable**: Built using FastMCP for sub-millisecond response times.
- **Self-Configuring**: One-command setup for all major AI ecosystem.
- **Deep Integration**: Launch simulations, render schematics, and control the VioraEDA GUI via AI.

Repository: [Janadasroor/vioraeda-mcp](https://github.com/Janadasroor/vioraeda-mcp)

```bash
pipx install vioraeda-mcp
vioraeda-mcp init
```

## File System Layout

| What | Linux | macOS | Windows |
|---|---|---|---|
| **Extensions** | `~/.config/VioraEDA/extensions/` | `~/Library/Application Support/VioraEDA/extensions/` | `%APPDATA%\VioraEDA\extensions\` |
| **Symbols** | `~/ViospiceLib/sym/` | `~/ViospiceLib/sym/` | `%USERPROFILE%\ViospiceLib\sym\` |
| **Models** | `~/ViospiceLib/lib/` | `~/ViospiceLib/lib/` | `%USERPROFILE%\ViospiceLib\lib\` |
| **Subcircuits** | `~/ViospiceLib/sub/` | `~/ViospiceLib/sub/` | `%USERPROFILE%\ViospiceLib\sub\` |
| **Footprints** | `~/ViospiceLib/footprints/` | `~/ViospiceLib/footprints/` | `%USERPROFILE%\ViospiceLib\footprints\` |
| **Native plugins** | `<build>/extensions/` | `<build>/extensions/` | `<build>/extensions/` |

The symbol and model libraries are auto-created on first launch.

## Licensing Compliance

VioSpice is licensed under the Apache License, Version 2.0. To ensure full compliance and avoid "GPL infection," the underlying simulation engine (**VioMATRIXC**) is built without GPL-licensed components (specifically the XSpice table models). This ensures that the entire VioSpice binary distribution is compatible with permissive open-source licensing.

## License

This project is licensed under the Apache-2.0 license - see the [LICENSE](LICENSE) file for details.

---
Copyright 2026 Janadasroor Team. Licensed under the Apache License, Version 2.0.
