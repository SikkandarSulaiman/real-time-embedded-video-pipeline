#!/usr/bin/env python3
"""
TCP socket communication module for WiFi-BLE Video Transfer application.
Handles TCP communication with camera devices.
"""

import socket
import time
from typing import Optional
from PyQt5.QtCore import QObject, pyqtSignal
from PyQt5.QtWidgets import QMessageBox

from ..config import (
    DEFAULT_CAM_ADDRESS, DEFAULT_CAM_PORT, DEFAULT_LOCAL_PORT,
    MAX_FRAME_SIZE, BUFFER_CLEANUP_THRESHOLD, BUFFER_CLEANUP_SIZE
)


class TcpClient(QObject):
    """
    TCP socket client for communication with camera devices.
    
    Handles frame reception using delimiter-based parsing (FF AA ... FF BB).
    Non-strict mode allows cross-packet frame assembly.
    """
    
    command_receiving_signal = pyqtSignal(bytes)
    stop_signal = pyqtSignal()
    connection_error = pyqtSignal(str)  # Signal for connection errors

    def __init__(self, cam_address: str = DEFAULT_CAM_ADDRESS, 
                 cam_port: int = DEFAULT_CAM_PORT, 
                 local_port: int = DEFAULT_LOCAL_PORT):
        """
        Initialize TCP socket client.
        
        Args:
            cam_address: Camera IP address
            cam_port: Camera TCP port
            local_port: Local port (optional, not used for TCP client mode)
        """
        super().__init__()
        self.cam_address = cam_address
        self.cam_port = cam_port
        self.local_port = local_port
        self.buffer_size = 65535

        self.pc_socket: Optional[socket.socket] = None
        self.running = False
        self.stop_signal.connect(self.stop)

        # Non-strict: buffer-based frame parsing with start/end delimiters
        self._buf = bytearray()
        self._in_frame = False
        self._max_frame = MAX_FRAME_SIZE  # 10MB limit to prevent memory explosion
        self._connection_attempts = 0
        self._max_connection_attempts = 3

    def _connect_with_retry(self) -> bool:
        """
        Attempt to establish TCP connection to camera with retry logic.
        
        Returns:
            bool: True if connection successful, False otherwise
        """
        for attempt in range(self._max_connection_attempts):
            try:
                self.pc_socket = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                self.pc_socket.settimeout(3.0)  # 3 second timeout for connection
                print(f"[TCP] Connection attempt {attempt + 1}/{self._max_connection_attempts} to {self.cam_address}:{self.cam_port}")
                self.pc_socket.connect((self.cam_address, self.cam_port))
                self.pc_socket.settimeout(0.3)  # 0.3 second timeout for receiving
                print(f"[TCP] Connected successfully to {self.cam_address}:{self.cam_port}")
                return True
            except socket.timeout:
                print(f"[TCP] Connection timeout on attempt {attempt + 1}")
                if self.pc_socket:
                    try:
                        self.pc_socket.close()
                    except Exception:
                        pass
                    self.pc_socket = None
                if attempt < self._max_connection_attempts - 1:
                    time.sleep(0.5)  # Brief delay before retry
            except Exception as e:
                print(f"[TCP] Connection error on attempt {attempt + 1}: {e}")
                if self.pc_socket:
                    try:
                        self.pc_socket.close()
                    except Exception:
                        pass
                    self.pc_socket = None
                if attempt < self._max_connection_attempts - 1:
                    time.sleep(0.5)  # Brief delay before retry
        
        print(f"[TCP] Failed to connect after {self._max_connection_attempts} attempts")
        return False

    def run(self) -> None:
        """Main reception loop."""
        # Establish connection
        if not self._connect_with_retry():
            error_msg = f"Failed to connect to {self.cam_address}:{self.cam_port} (TCP)"
            print(f"[TCP] {error_msg}")
            self.connection_error.emit(error_msg)
            return

        self.running = True
        try:
            while self.running:
                try:
                    data = self.pc_socket.recv(self.buffer_size)
                    if not data:
                        # Connection closed by server
                        print("[TCP] Connection closed by server")
                        if self.running:
                            error_msg = "Connection closed by server (TCP)"
                            print(f"[TCP] {error_msg}")
                            self.connection_error.emit(error_msg)
                        break
                except socket.timeout:
                    continue
                except Exception as e:
                    print(f"[TCP] Receive error: {e}")
                    if self.running:
                        error_msg = f"Failed to receive packets (TCP): {e}"
                        self.connection_error.emit(error_msg)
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
            if not self.pc_socket or not self.running:
                print("[TCP] Not connected or already stopped")
                return
                
            data = bytes.fromhex(hex_str.replace(" ", ""))
            self.pc_socket.send(data)
            print(f"[TCP] Sent command: {hex_str}")
        except Exception as e:
            print(f"[TCP] Failed to send command: {e}")

    def stop(self) -> None:
        """Stop the socket client and close connection."""
        self.running = False
        try:
            if self.pc_socket:
                self.pc_socket.close()
                print("[TCP] Socket closed")
        except Exception:
            pass
        self.pc_socket = None
    
    def get_connection_info(self) -> dict:
        """Get current connection information."""
        return {
            'cam_address': self.cam_address,
            'cam_port': self.cam_port,
            'local_port': self.local_port,
            'running': self.running,
            'buffer_size': len(self._buf) if hasattr(self, '_buf') else 0,
            'protocol': 'TCP'
        }

