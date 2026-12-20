# Copyright 2026 Janada Sroor
# SPDX-License-Identifier: Apache-2.0
"""Smart Signal Block inspection automation (replaces block_shaper.flux)."""

from vspice import ui


def list_smart_signal_blocks():
    """Inspect active schematic context via the real vspice.ui bridge."""
    proxy = ui.connect()
    try:
        ctx = proxy.get_schematic_context()
    finally:
        proxy.disconnect()

    components = ctx.get("components", []) if isinstance(ctx, dict) else []
    for comp in components:
        if comp.get("type") == "SmartSignalBlock":
            print(f"Found SmartSignalBlock: {comp.get('ref', '')}")
    print("Inspection complete.")


if __name__ == "__main__":
    list_smart_signal_blocks()
