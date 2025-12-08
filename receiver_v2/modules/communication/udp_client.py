#!/usr/bin/env python3
"""
UDP socket communication module for WiFi-BLE Video Transfer application.
Handles UDP communication with camera devices.

Protocol (SERVER MODE - PC acts as UDP receiver, nRF acts as UDP sender):
  1. PC binds to local port and waits for datagrams
  2. nRF sends frames via UDP to PC address:port
  3. Frame format: delimiter-based [FF AA ... FF BB]
"""

import socket
from typing import Optional
from PyQt5.QtWidgets import QMessageBox

from .base_socket_client import BaseSocketClient
from ..config import (
    DEFAULT_CAM_ADDRESS, DEFAULT_CAM_PORT, DEFAULT_LOCAL_PORT,
    UDP_BUFFER_SIZE, MAX_FRAME_SIZE, BUFFER_CLEANUP_THRESHOLD, BUFFER_CLEANUP_SIZE
)


class UdpClient(BaseSocketClient):
    """
    UDP socket receiver for communication with camera devices.
    
    Server flow (PC acts as RECEIVER, nRF acts as SENDER):
    1. Bind to local port (0.0.0.0:local_port)
    2. Receive datagrams from nRF camera
    3. Parse frames using delimiter-based protocol (FF AA ... FF BB)
    4. Can send commands back to nRF via connected socket
    """

    def __init__(self, cam_address: str = DEFAULT_CAM_ADDRESS, 
                 cam_port: int = DEFAULT_CAM_PORT, 
                 local_port: int = DEFAULT_LOCAL_PORT):
        """
        Initialize UDP socket receiver.
        
        Args:
            cam_address: Expected camera IP address (for sending commands back)
            cam_port: Expected camera UDP port (for sending commands back)
            local_port: Local UDP port to bind and receive on
        """
        super().__init__(cam_address, cam_port, local_port)
        self.buffer_size = UDP_BUFFER_SIZE

        self.pc_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.pc_socket.bind(('0.0.0.0', self.local_port))  # Bind to all interfaces
        self.pc_socket.connect((cam_address, cam_port))  # Connect for sending commands back
        self.pc_socket.settimeout(0.3)

        print(f"[UDP Server] ✓ Bound to 0.0.0.0:{self.local_port}, ready to receive from nRF")

        self.running = True

        # Non-strict: buffer-based frame parsing with start/end delimiters
        self._buf = bytearray()
        self._in_frame = False
        self._max_frame = MAX_FRAME_SIZE  # 10MB limit to prevent memory explosion

    def run(self) -> None:
        """Main reception loop."""
        try:
            while self.running:
                try:
                    data = self.pc_socket.recv(self.buffer_size)
                except socket.timeout:
                    continue
                except Exception:
                    if self.running:
                        QMessageBox.critical(None, "Error", "Failed to receive packets (UDP)")
                    break

                self._buf.extend(data)

                # May extract multiple frames in one iteration
                extracted = True
                while extracted:
                    extracted = self._try_extract_delimited()
                    
                # Backpressure: if buffer gets too large, discard front half
                if len(self._buf) > BUFFER_CLEANUP_THRESHOLD:
                    del self._buf[:BUFFER_CLEANUP_SIZE]
        finally:
            self.stop()

    def _try_extract_delimited(self) -> bool:
        """
        Non-strict frame extraction: FF AA ... FF BB
        - Does not rely on length fields
        - Allows cross-packet assembly
        
        Returns:
            bool: True if a frame was extracted, False otherwise
        """
        # Find start marker
        start_pos = self._buf.find(b"\xFF\xAA")
        if start_pos == -1:
            # Keep only a small tail to prevent header tearing
            if len(self._buf) > 4:
                del self._buf[:-4]
            return False

        # Discard garbage before start marker
        if start_pos > 0:
            del self._buf[:start_pos]

        # Find end marker
        end_pos = self._buf.find(b"\xFF\xBB", 2)  # Start from 2 to avoid treating header as tail
        if end_pos == -1:
            # Frame not complete yet
            # Protection: if single frame is too large, discard and restart
            if len(self._buf) > self._max_frame:
                del self._buf[:2]  # Discard first two bytes, try to realign
                return True
            return False

        total_length = end_pos + 2   # end_pos is start of tail marker, +2 includes tail bytes
        full_frame = bytes(self._buf[:total_length])
        self.command_receiving_signal.emit(full_frame)
        del self._buf[:total_length]
        return True

    def send_command(self, hex_str: str) -> None:
        """
        Send hexadecimal command string to camera.
        
        Args:
            hex_str: Hexadecimal command string, e.g., '55 0F AA'
        """
        try:
            data = bytes.fromhex(hex_str.replace(" ", ""))
            # Already connected, use send() directly
            self.pc_socket.send(data)
        except Exception:
            QMessageBox.critical(None, "Error", "Failed to send command (UDP)")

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
