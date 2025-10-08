#!/usr/bin/env python3
"""
Modular WiFi-BLE Video Transfer Application
Entry point using the new modular architecture.
"""

import sys
import os

# Add the modules directory to the Python path
sys.path.insert(0, os.path.join(os.path.dirname(__file__), 'modules'))

from modules.ui.main_window import main

if __name__ == "__main__":
    main()