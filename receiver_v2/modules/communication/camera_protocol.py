#!/usr/bin/env python3
"""
Camera protocol handler module for WiFi-BLE Video Transfer application.
Handles camera data processing and protocol parsing for different data types.
"""

import time
import configparser
from io import BytesIO
from PIL import Image

from ..core.image_processing import ImageProcessor
from ..config import image_config


class CameraDataProcessor:
    """
    Camera data processor for handling different types of camera data frames.
    
    Processes framed data with format: FF AA | type | len(4 LE) | payload | FF BB
    Supports both RGB565 and JPEG frame types with throughput monitoring.
    """
    
    def __init__(self):
        """Initialize the camera data processor."""
        self._bytes_accum = 0
        self._frames_accum = 0
        self._t0 = time.time()
        self.image_processor = ImageProcessor()
        
        # Load image format from config
        config = configparser.ConfigParser()
        config.read('config.ini')
        self.image_format = config.get('DEFAULT', 'ImageFormat', fallback='RGB565').upper()
        if self.image_format not in ['RGB565', 'JPEG']:
            self.image_format = 'RGB565'

    def process_command(self, command: bytes) -> str:
        """
        Process camera command/frame data based on configured image format.
        
        Args:
            command: Raw command bytes from camera
            
        Returns:
            str: Processing result message
        """
        # Validate frame structure
        if not (command.startswith(b"\xFF\xAA") and command.endswith(b"\xFF\xBB")):
            return "Invalid start/stop marker"

        if len(command) < 9:
            return "Invalid packet length"

        # Extract frame type and payload
        frame_type = command[2]
        payload = command[7:-2] if len(command) >= 9 else b""
        
        # Process based on frame type
        if frame_type == 0x01:
            # Image data - process based on configured format
            if self.image_format == 'JPEG':
                return self._process_jpeg_frame(len(payload), payload)
            else:  # RGB565
                return self._process_rgb565_frame(len(payload), payload)
        elif frame_type == 0x02:
            # Camera info/status data
            try:
                info = payload.decode("utf-8", errors="ignore")
            except Exception:
                info = ""
            return f"Connected to WiFi Camera!\n{info}"
        else:
            return f"Type 0x{frame_type:02X} ignored"

    def _process_rgb565_frame(self, size: int, data: bytes) -> str:
        """
        Process RGB565 frame data (display directly without JPEG conversion).
        
        Args:
            size: Frame size in bytes
            data: RGB565 frame data
            
        Returns:
            str: Processing result message
        """
        # Validate RGB565 data size
        width, height = image_config.dimensions
        expected_size = width * height * 2
        
        if size != expected_size:
            return f"Invalid RGB565 size: {size} bytes (expected {expected_size} for {width}x{height})"
        
        if not self.image_processor.is_valid_rgb565_size(data):
            return f"Invalid RGB565 data: {len(data)} bytes (expected {expected_size})"

        # Update statistics (RGB565 is displayed directly without conversion)
        self._bytes_accum += size
        self._frames_accum += 1
        
        # Generate status message with throughput stats
        return self._generate_status_message(size, width, height)

    def _process_jpeg_frame(self, size: int, data: bytes) -> str:
        """
        Process JPEG frame data.
        
        Args:
            size: Frame size in bytes
            data: JPEG frame data
            
        Returns:
            str: Processing result message
        """
        # Validate JPEG markers
        if not self.image_processor.has_jpeg_markers(data):
            return f"Invalid JPEG markers in frame of {size} bytes"
        
        # Save JPEG data directly
        try:
            Image.open(BytesIO(data)).save("img.jpg", "JPEG")
        except Exception as e:
            return f"JPEG processing error: {e}"

        # Update statistics
        self._bytes_accum += size
        self._frames_accum += 1
        
        # Generate status message with throughput stats
        return self._generate_status_message_jpeg(size)

    def _generate_status_message_jpeg(self, size: int) -> str:
        """
        Generate status message for JPEG with throughput statistics.
        
        Args:
            size: Frame size in bytes
            
        Returns:
            str: Status message with optional throughput stats
        """
        now = time.time()
        dt = now - self._t0
        
        base_msg = f"JPEG FrameSize: {size} Bytes"
        
        # Add throughput stats if enough time has passed
        if dt >= 1.0:
            fps = self._frames_accum / dt
            kbps = (self._bytes_accum * 8) / 1024.0 / dt
            throughput_msg = f" | FPS: {fps:.2f} | Throughput: {kbps:.2f} kbps"
            
            # Reset statistics
            self._t0 = now
            self._bytes_accum = 0
            self._frames_accum = 0
            
            return base_msg + throughput_msg
        
        return base_msg

    def _generate_status_message(self, size: int, width: int, height: int) -> str:
        """
        Generate status message with throughput statistics.
        
        Args:
            size: Frame size in bytes
            width: Frame width
            height: Frame height
            
        Returns:
            str: Status message with optional throughput stats
        """
        now = time.time()
        dt = now - self._t0
        
        base_msg = f"RGB565 FrameSize: {size} Bytes ({width}x{height})"
        
        # Add throughput stats if enough time has passed
        if dt >= 1.0:
            fps = self._frames_accum / dt
            kbps = (self._bytes_accum * 8) / 1024.0 / dt
            throughput_msg = f" | FPS: {fps:.2f} | Throughput: {kbps:.2f} kbps"
            
            # Reset statistics
            self._t0 = now
            self._bytes_accum = 0
            self._frames_accum = 0
            
            return base_msg + throughput_msg
        
        return base_msg

    def reset_statistics(self) -> None:
        """Reset throughput statistics."""
        self._bytes_accum = 0
        self._frames_accum = 0
        self._t0 = time.time()

    def get_statistics(self) -> dict:
        """
        Get current statistics.
        
        Returns:
            dict: Current statistics including bytes, frames, and time
        """
        now = time.time()
        dt = now - self._t0
        
        return {
            'bytes_accumulated': self._bytes_accum,
            'frames_accumulated': self._frames_accum,
            'time_elapsed': dt,
            'fps': self._frames_accum / max(dt, 0.001),
            'kbps': (self._bytes_accum * 8) / 1024.0 / max(dt, 0.001)
        }


class LegacyDataProcessor(CameraDataProcessor):
    """
    Legacy JPEG data processor for backward compatibility.
    
    Processes JPEG frames instead of RGB565 frames.
    """
    
    def _process_jpeg_frame(self, size: int, data: bytes) -> str:
        """
        Process JPEG frame data (legacy support).
        
        Args:
            size: Frame size in bytes
            data: JPEG frame data
            
        Returns:
            str: Processing result message
        """
        # Validate JPEG markers
        if not self.image_processor.has_jpeg_markers(data):
            return "Invalid JPEG markers"
        
        # Save JPEG data directly
        try:
            Image.open(BytesIO(data)).save("img.jpg", "JPEG")
        except Exception as e:
            return f"JPEG processing error: {e}"

        # Update statistics
        self._bytes_accum += size
        self._frames_accum += 1
        
        # Generate status message
        now = time.time()
        dt = now - self._t0
        
        base_msg = f"JPEG FrameSize: {size} Bytes"
        
        if dt >= 1.0:
            fps = self._frames_accum / dt
            kbps = (self._bytes_accum * 8) / 1024.0 / dt
            throughput_msg = f" | FPS: {fps:.2f} | Throughput: {kbps:.2f} kbps"
            
            # Reset statistics
            self._t0 = now
            self._bytes_accum = 0
            self._frames_accum = 0
            
            return base_msg + throughput_msg
        
        return base_msg

    def process_command(self, command: bytes) -> str:
        """
        Process camera command with JPEG support.
        
        Args:
            command: Raw command bytes from camera
            
        Returns:
            str: Processing result message
        """
        # Validate frame structure
        if not (command.startswith(b"\xFF\xAA") and command.endswith(b"\xFF\xBB")):
            return "Invalid start/stop marker"

        if len(command) < 9:
            return "Invalid packet length"

        # Extract frame type and payload
        frame_type = command[2]
        payload = command[7:-2] if len(command) >= 9 else b""
        
        # Process based on frame type
        if frame_type == 0x01:
            # Check if payload looks like JPEG or RGB565
            if self.image_processor.has_jpeg_markers(payload):
                return self._process_jpeg_frame(len(payload), payload)
            else:
                return self._process_rgb565_frame(len(payload), payload)
        elif frame_type == 0x02:
            # Camera info/status data
            try:
                info = payload.decode("utf-8", errors="ignore")
            except Exception:
                info = ""
            return f"Connected to WiFi Camera!\n{info}"
        else:
            return f"Type 0x{frame_type:02X} ignored"


# Backward compatibility alias
ArducamMegaCameraDataProcess = CameraDataProcessor