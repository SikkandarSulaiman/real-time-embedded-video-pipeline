#!/usr/bin/env python3
"""
Configuration module for WiFi-BLE Video Transfer application.
Contains all global constants and configuration management.
"""

from typing import Tuple

# ====== Strict Mode Configuration ======
STRICT_MODE = False

# ====== Image Configuration ======
# Default values - can be overridden by config.ini
IMAGE_WIDTH = 320    # Default image width
IMAGE_HEIGHT = 240   # Default image height
IMAGE_FORMAT = "RGB565"  # Default image format: "RGB565", "YUV422", or "JPEG"

def load_config_from_file():
    """Load configuration from config.ini file and update global constants."""
    import configparser
    import os
    
    config = configparser.ConfigParser()
    config_path = os.path.join(os.path.dirname(os.path.dirname(__file__)), 'config.ini')
    
    if os.path.exists(config_path):
        config.read(config_path)
        
        global IMAGE_WIDTH, IMAGE_HEIGHT, RGB565_WIDTH, RGB565_HEIGHT
        global YUV422_WIDTH, YUV422_HEIGHT, IMAGE_FORMAT
        
        # Load image dimensions
        IMAGE_WIDTH = config.getint('DEFAULT', 'ImageWidth', fallback=320)
        IMAGE_HEIGHT = config.getint('DEFAULT', 'ImageHeight', fallback=240)
        
        # Update deprecated variables for backward compatibility
        RGB565_WIDTH = IMAGE_WIDTH
        RGB565_HEIGHT = IMAGE_HEIGHT
        YUV422_WIDTH = IMAGE_WIDTH
        YUV422_HEIGHT = IMAGE_HEIGHT
        
        IMAGE_FORMAT = config.get('DEFAULT', 'ImageFormat', fallback='RGB565').upper()
        
        return True
    return False


# ====== BLE Constants ======
SERVICE_UUID = "6e400001-b5a3-f393-e0a9-e50e24dcca3e"
RX_CHAR_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca3e"   # Write characteristic
TX_CHAR_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca3e"   # Image fragment notification
IMG_INFO_CHAR_UUID = "6e400004-b5a3-f393-e0a9-e50e24dcca3e"   # Frame length info (optional)
RSSI_CHAR_UUID = "6e400005-b5a3-f393-e0a9-e50e24dcca3e"   # RSSI notification (optional)

# ====== WiFi Communication Constants ======
DEFAULT_CAM_ADDRESS = '192.168.1.1'
DEFAULT_CAM_PORT = 60010
DEFAULT_LOCAL_PORT = 60000
WIFI_PROTOCOL = "TCP"  # Default WiFi protocol: "TCP" or "UDP"
UDP_BUFFER_SIZE = 65535

# ====== Frame Processing Constants ======
MAX_FRAME_SIZE = 10_000_000  # 10MB limit to prevent memory explosion
BUFFER_CLEANUP_THRESHOLD = 8 * 1024 * 1024  # 8MB buffer cleanup threshold
BUFFER_CLEANUP_SIZE = 4 * 1024 * 1024  # Remove 4MB when cleaning

# ====== Control System Constants ======
PID_KP = 9e-6
PID_KI = 0.0
PID_KD = 1e-7
PID_I_LIMIT = 0.5
PID_OUT_LIMIT = 3.0

TXP_MIN = -30
TXP_MAX = 20
TXP_DEFAULT = 20
RATE_TARGET_BPS = 800_000.0  # Fixed target: 800 kbps

EWMA_TAU_SEC = 2.8  # Smoothing time constant
PRINT_EVERY_SEC = 1.0  # Statistics print interval

DEBUG_FRAME_FILENAME = "debug_frame_rgb565.bin"

class ImageConfig:
    """Manages image configuration settings."""
    
    def __init__(self):
        # Load from config file first
        load_config_from_file()
        
        # Use unified dimensions
        self._width = IMAGE_WIDTH
        self._height = IMAGE_HEIGHT
        self._yuv422_width = IMAGE_WIDTH
        self._yuv422_height = IMAGE_HEIGHT
    
    @property
    def width(self) -> int:
        return self._width
    
    @property
    def height(self) -> int:
        return self._height
    
    @property
    def dimensions(self) -> Tuple[int, int]:
        """Get current dimensions as tuple (width, height)."""
        return (self._width, self._height)
    
    @property
    def expected_rgb565_size(self) -> int:
        """Calculate expected RGB565 data size (2 bytes per pixel)."""
        return self._width * self._height * 2
    
    @property
    def expected_yuv422_size(self) -> int:
        """Calculate expected YUV422 data size (2 bytes per pixel: YUYV format)."""
        return self._yuv422_width * self._yuv422_height * 2
    
    @property
    def yuv422_dimensions(self) -> Tuple[int, int]:
        """Get YUV422 dimensions as tuple (width, height)."""
        return (self._yuv422_width, self._yuv422_height)
    
    def set_dimensions(self, width: int, height: int) -> None:
        """Set image dimensions (applies to all formats)."""
        if width <= 0 or height <= 0:
            raise ValueError("Width and height must be positive")
        
        self._width = width
        self._height = height
        self._yuv422_width = width
        self._yuv422_height = height
        print(f"Image dimensions set to: {width}x{height}")
    
    def validate_rgb565_size(self, data_size: int) -> bool:
        """Check if data size matches RGB565 format."""
        return data_size == self.expected_rgb565_size
    
    def set_yuv422_dimensions(self, width: int, height: int) -> None:
        """Set YUV422 image dimensions (deprecated - use set_dimensions instead)."""
        self.set_dimensions(width, height)
    
    def validate_yuv422_size(self, data_size: int) -> bool:
        """Check if data size matches YUV422 format."""
        return data_size == self.expected_yuv422_size


# Global image configuration instance
image_config = ImageConfig()

def set_rgb565_dimensions(width: int, height: int) -> None:
    """Global function to set image dimensions (for backward compatibility)."""
    image_config.set_dimensions(width, height)
    
    # Update global constants for backward compatibility
    global RGB565_WIDTH, RGB565_HEIGHT
    RGB565_WIDTH = width
    RGB565_HEIGHT = height
    RGB565_WIDTH = IMAGE_WIDTH
    RGB565_HEIGHT = IMAGE_HEIGHT
    YUV422_WIDTH = IMAGE_WIDTH
    YUV422_HEIGHT = IMAGE_HEIGHT
