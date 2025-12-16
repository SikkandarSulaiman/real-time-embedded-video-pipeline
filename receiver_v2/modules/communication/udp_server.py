#!/usr/bin/env python3
"""
UDP socket communication module for WiFi-BLE Video Transfer application.
Handles UDP communication with camera devices.

Protocol (SERVER MODE - PC acts as UDP receiver, nRF acts as UDP sender):
  1. PC binds to local port and waits for datagrams
  2. nRF sends frames via UDP to PC address:port
  3. Frame format: [4-byte size (little-endian, uint32_t)][frame_data]
"""

import socket
from typing import Optional
from PyQt5.QtWidgets import QMessageBox

from .base_socket_client import BaseSocketClient
from ..config import (
    DEFAULT_CAM_ADDRESS, DEFAULT_CAM_PORT, DEFAULT_LOCAL_PORT,
    UDP_BUFFER_SIZE, MAX_FRAME_SIZE, BUFFER_CLEANUP_THRESHOLD, BUFFER_CLEANUP_SIZE
)


class UdpServer(BaseSocketClient):
    """
    UDP socket receiver for communication with camera devices.
    
    Server flow (PC acts as RECEIVER, nRF acts as SENDER):
    1. Bind to local port (0.0.0.0:local_port)
    2. Receive datagrams from nRF camera
    3. Parse frames using delimiter-based protocol (FF AA ... FF BB)
    4. Can send commands back to nRF via connected socket
    """

    def __init__(self, bind_address: str = '0.0.0.0', 
                 cam_port: int = DEFAULT_CAM_PORT, 
                 local_port: int = DEFAULT_LOCAL_PORT):
        """
        Initialize UDP socket receiver.
        
        Args:
            bind_address: Local IP address to bind to (default: '0.0.0.0' for all interfaces)
            cam_port: Not used (kept for backward compatibility)
            local_port: Local UDP port to bind and receive on
        """
        super().__init__(bind_address, cam_port, local_port)
        self.bind_address = bind_address
        self.buffer_size = UDP_BUFFER_SIZE

        self.pc_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.pc_socket.bind((self.bind_address, self.local_port))  # Bind to specified interface
        self.pc_socket.settimeout(0.3)

        print(f"[UDP Server] ✓ Bound to {self.bind_address}:{self.local_port}, ready to receive from nRF")

        self.running = True
        self.last_sender_address = None  # Track last sender for sending commands back

        # 4-byte size protocol (little-endian uint32_t, same as TCP/nRF)
        self._buf = bytearray()
        self._max_frame = MAX_FRAME_SIZE  # 10MB limit to prevent memory explosion

    def run(self) -> None:
        """Main reception loop - 4-byte size protocol (little-endian)."""
        try:
            while self.running:
                try:
                    data, sender_address = self.pc_socket.recvfrom(self.buffer_size)
                    self.last_sender_address = sender_address  # Track sender for command replies
                except socket.timeout:
                    continue
                except Exception:
                    if self.running:
                        QMessageBox.critical(None, "Error", "Failed to receive packets (UDP)")
                    break

                self._buf.extend(data)

                # Try to extract frames using 4-byte size protocol (little-endian)
                extracted = True
                while extracted:
                    extracted = self._try_extract_sized_frame()
                    
                # Backpressure: if buffer gets too large, discard front half
                if len(self._buf) > BUFFER_CLEANUP_THRESHOLD:
                    del self._buf[:BUFFER_CLEANUP_SIZE]
        finally:
            self.stop()

    def _try_extract_sized_frame(self) -> bool:
        """
        Extract frame using 4-byte size protocol (little-endian, uint32_t).
        Frame format: 4-byte size (little-endian) + frame data
        
        Returns:
            bool: True if a frame was extracted, False otherwise
        """
        # Need at least 4 bytes for size
        if len(self._buf) < 4:
            return False

        # Parse 4-byte size (little-endian), matching nRF uint32_t format
        frame_size = int.from_bytes(self._buf[0:4], byteorder='little', signed=False)
        
        # Validate frame size
        if frame_size > self._max_frame or frame_size == 0:
            # Invalid size, discard first byte and try again
            del self._buf[0]
            return True
        
        # Check if full frame is available
        total_needed = 4 + frame_size
        if len(self._buf) < total_needed:
            # Not enough data yet
            return False
        
        # Extract frame (without 4-byte header)
        frame_data = bytes(self._buf[4:total_needed])
        self.command_receiving_signal.emit(frame_data)
        
        # Remove processed data
        del self._buf[:total_needed]
        return True

    def send_command(self, hex_str: str) -> None:
        """
        Send hexadecimal command string to camera.
        
        Args:
            hex_str: Hexadecimal command string, e.g., '55 0F AA'
        """
        try:
            data = bytes.fromhex(hex_str.replace(" ", ""))
            # Send back to the last sender address
            if self.last_sender_address:
                self.pc_socket.sendto(data, self.last_sender_address)
            else:
                print("[UDP Server] Warning: No sender address known, cannot send command")
        except Exception as e:
            QMessageBox.critical(None, "Error", f"Failed to send command (UDP): {e}")

    def stop(self) -> None:
        """Stop the socket client and close connection."""
        self.running = False
        try:
            self.pc_socket.close()
        except Exception:
            pass
    
    def get_connection_info(self) -> dict:
        """Get current connection information."""
        return {
            'cam_address': self.cam_address,
            'cam_port': self.cam_port,
            'local_port': self.local_port,
            'running': self.running,
            'buffer_size': len(self._buf) if hasattr(self, '_buf') else 0,
            'protocol': 'UDP (Delimiter-based)'
        }
