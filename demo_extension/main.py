# Copyright 2026 Janada Sroor
# SPDX-License-Identifier: Apache-2.0
"""Demo Python extension for VioraEDA (replaces main.flux)."""

import math


def init_ext():
    value = math.sin(1.0)
    print(f"Demo Extension Activated! (sin(1.0) = {value:.6f})")


def show_info():
    print("This is a dynamically loaded Python extension.")
