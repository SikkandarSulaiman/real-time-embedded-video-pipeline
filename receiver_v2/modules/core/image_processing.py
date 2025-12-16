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
    def yuv422_to_rgb888(yuv422_data: bytes, width: int, height: int) -> np.ndarray:
        """
        Convert YUV422 (YUYV) format to RGB888 numpy array.
        
        YUV422 format: Y0 U0 Y1 V0 (4 bytes for 2 pixels)
        Each pixel uses 2 bytes on average (shared U/V components).
        
        Args:
            yuv422_data: Raw YUV422 data (YUYV format)
            width: Image width
            height: Image height
            
        Returns:
            np.ndarray: RGB888 image (height, width, 3) uint8
        """
        expected_size = width * height * 2
        if len(yuv422_data) != expected_size:
            raise ValueError(
                f"Invalid YUV422 data size. Expected {expected_size} bytes "
                f"for {width}x{height}, got {len(yuv422_data)}"
            )
        
        # Convert to numpy array
        yuv_array = np.frombuffer(yuv422_data, dtype=np.uint8)
        
        # Reshape to (height, width, 2) - each pixel pair has 4 bytes: Y0 U Y1 V
        yuv_packed = yuv_array.reshape(height, width // 2, 4)
        
        # Extract Y, U, V components
        y0 = yuv_packed[:, :, 0].astype(np.float32)
        u = yuv_packed[:, :, 1].astype(np.float32)
        y1 = yuv_packed[:, :, 2].astype(np.float32)
        v = yuv_packed[:, :, 3].astype(np.float32)
        
        # Interleave Y0 and Y1 to get full Y component
        y = np.zeros((height, width), dtype=np.float32)
        y[:, 0::2] = y0
        y[:, 1::2] = y1
        
        # Expand U and V to full width (repeat each value twice)
        u_expanded = np.repeat(u, 2, axis=1)
        v_expanded = np.repeat(v, 2, axis=1)
        
        # YUV to RGB conversion (ITU-R BT.601)
        # R = Y + 1.402 * (V - 128)
        # G = Y - 0.344136 * (U - 128) - 0.714136 * (V - 128)
        # B = Y + 1.772 * (U - 128)
        u_centered = u_expanded - 128.0
        v_centered = v_expanded - 128.0
        
        r = y + 1.402 * v_centered
        g = y - 0.344136 * u_centered - 0.714136 * v_centered
        b = y + 1.772 * u_centered
        
        # Clip to [0, 255] and convert to uint8
        r = np.clip(r, 0, 255).astype(np.uint8)
        g = np.clip(g, 0, 255).astype(np.uint8)
        b = np.clip(b, 0, 255).astype(np.uint8)
        
        # Stack into RGB888 image
        rgb888 = np.stack([r, g, b], axis=-1)
        return rgb888
    
    @staticmethod
    def is_valid_yuv422_size(data: bytes, width: int = 320, height: int = 240) -> bool:
        """
        Check if data size is valid for YUV422 format.
        
        Args:
            data: YUV422 data to validate
            width: Expected image width
            height: Expected image height
            
        Returns:
            bool: True if size matches YUV422 format (width * height * 2)
        """
        expected_size = width * height * 2
        return len(data) == expected_size
    
    @staticmethod
    def validate_image_data(data: bytes, format_type: str = "rgb565") -> bool:
        """
        Validate image data based on format type.
        
        Args:
            data: Image data to validate
            format_type: Expected format ("rgb565", "yuv422", or "jpeg")
            
        Returns:
            bool: True if data is valid for the specified format
        """
        if format_type.lower() == "jpeg":
            return ImageProcessor.has_jpeg_markers(data)
        elif format_type.lower() == "rgb565":
            return ImageProcessor.is_valid_rgb565_size(data)
        elif format_type.lower() == "yuv422":
            return ImageProcessor.is_valid_yuv422_size(data)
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