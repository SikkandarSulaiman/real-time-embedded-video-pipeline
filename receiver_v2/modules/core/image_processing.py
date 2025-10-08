#!/usr/bin/env python3
"""
Image processing module for WiFi-BLE Video Transfer application.
Handles RGB565 to RGB888 conversion and image format validation.
"""

import numpy as np
from typing import Tuple

from ..config import image_config


class ImageProcessor:
    """Pure image processing logic - no UI dependencies."""
    
    @staticmethod
    def has_jpeg_markers(data: bytes) -> bool:
        """Check if data has JPEG start/end markers."""
        return len(data) >= 4 and data[:2] == b"\xFF\xD8" and data[-2:] == b"\xFF\xD9"
    
    @staticmethod
    def is_valid_rgb565_size(data: bytes, width: int = None, height: int = None) -> bool:
        """Check if data size matches RGB565 format (2 bytes per pixel)."""
        if width is None or height is None:
            width, height = image_config.dimensions
        
        expected_size = width * height * 2
        return len(data) == expected_size
    
    @staticmethod
    def rgb565_to_rgb888(rgb565_data: bytes, width: int = None, height: int = None) -> np.ndarray:
        """
        Convert RGB565 data to RGB888 format numpy array.
        
        Args:
            rgb565_data: Raw RGB565 image data
            width: Image width (uses global config if None)
            height: Image height (uses global config if None)
            
        Returns:
            numpy.ndarray: RGB888 image array with shape (height, width, 3)
            
        Raises:
            ValueError: If data size doesn't match expected RGB565 format
        """
        if width is None or height is None:
            width, height = image_config.dimensions
            
        expected_size = width * height * 2
        if len(rgb565_data) != expected_size:
            raise ValueError(
                f"Data size mismatch: expected {expected_size} bytes "
                f"for {width}x{height} RGB565, got {len(rgb565_data)} bytes"
            )
        
        # Convert bytes to 16-bit unsigned integer array
        rgb565_array = np.frombuffer(rgb565_data, dtype=np.uint16)
        rgb565_array = rgb565_array.reshape(height, width)
        
        # Extract RGB components (RGB565: RRRRR GGGGGG BBBBB)
        r5 = (rgb565_array >> 11) & 0x1F       # Extract 5-bit red
        g6 = (rgb565_array >> 5) & 0x3F        # Extract 6-bit green
        b5 = rgb565_array & 0x1F                # Extract 5-bit blue
        
        # Expand to 8 bits (by left shifting and copying high bits)
        r8 = (r5 << 3) | (r5 >> 2)             # 5-bit to 8-bit
        g8 = (g6 << 2) | (g6 >> 4)             # 6-bit to 8-bit  
        b8 = (b5 << 3) | (b5 >> 2)             # 5-bit to 8-bit
        
        # Combine into RGB888 image
        rgb888 = np.stack([r8, g8, b8], axis=-1).astype(np.uint8)
        return rgb888
    
    @staticmethod
    def validate_image_data(data: bytes, format_type: str = "rgb565") -> bool:
        """
        Validate image data based on format type.
        
        Args:
            data: Image data to validate
            format_type: Expected format ("rgb565" or "jpeg")
            
        Returns:
            bool: True if data is valid for the specified format
        """
        if format_type.lower() == "jpeg":
            return ImageProcessor.has_jpeg_markers(data)
        elif format_type.lower() == "rgb565":
            return ImageProcessor.is_valid_rgb565_size(data)
        else:
            raise ValueError(f"Unsupported format type: {format_type}")


# Convenience functions for backward compatibility
def _has_jpeg_markers(buf: bytes) -> bool:
    """Backward compatibility function."""
    return ImageProcessor.has_jpeg_markers(buf)


def _is_valid_rgb565_size(buf: bytes) -> bool:
    """Backward compatibility function."""
    return ImageProcessor.is_valid_rgb565_size(buf)


def rgb565_to_rgb888(rgb565_data: bytes, width: int, height: int) -> np.ndarray:
    """Backward compatibility function."""
    return ImageProcessor.rgb565_to_rgb888(rgb565_data, width, height)