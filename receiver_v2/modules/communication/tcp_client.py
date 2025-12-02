#!/usr/bin/env python3
"""
TCP socket communication module for WiFi-BLE Video Transfer application.
Handles TCP communication with camera devices using frame size protocol.

Protocol:
  1. Client connects and waits for commands
  2. On "start stream" command (0x09 0x01): server begins sending frames
  3. Frame format: [FF AA 01][size:4LE][data:N][FF BB]
  4. Bidirectional: client can send commands, server sends frames
"""

import socket
import struct
import time
from typing import Optional
from PyQt5.QtCore import pyqtSignal

from .base_socket_client import BaseSocketClient
from ..config import (
    DEFAULT_CAM_ADDRESS, DEFAULT_CAM_PORT, DEFAULT_LOCAL_PORT,
    MAX_FRAME_SIZE
)


class TcpClient(BaseSocketClient):
    """
    TCP socket client for communication with camera devices.
    
    Connection flow:
    1. On WiFi Connect: Establish TCP connection but DON'T start receiving frames
    2. Wait for user to send command (e.g., 0x09 0x01 to start stream)
    3. Only after start command does server begin sending frames
    4. Client receives frames continuously until stop command
    """

    def __init__(self, cam_address: str = DEFAULT_CAM_ADDRESS,
                 cam_port: int = DEFAULT_CAM_PORT,
                 local_port: int = DEFAULT_LOCAL_PORT):
        """
        Initialize TCP socket client.

        Args:
            cam_address: Camera IP address
            cam_port: Camera TCP port
            local_port: Local port (not used for TCP client mode)
        """
        super().__init__(cam_address, cam_port, local_port)

        self.pc_socket: Optional[socket.socket] = None
        self.streaming = False  # Flag to track if frames should be received

        self._max_connection_attempts = 3
        self._max_frame_size = MAX_FRAME_SIZE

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
                print(f"[TCP] Attempt {attempt + 1}/{self._max_connection_attempts}: Connecting to {self.cam_address}:{self.cam_port}...")
                self.pc_socket.connect((self.cam_address, self.cam_port))
                self.pc_socket.settimeout(5.0)
                print(f"[TCP] ✓ Connected successfully! Waiting for start stream command...")
                return True
            except socket.timeout:
                print(f"[TCP] ✗ Timeout on attempt {attempt + 1}")
                if self.pc_socket:
                    try:
                        self.pc_socket.close()
                    except Exception:
                        pass
                    self.pc_socket = None
                if attempt < self._max_connection_attempts - 1:
                    time.sleep(0.5)
            except Exception as e:
                print(f"[TCP] ✗ Connection error on attempt {attempt + 1}: {type(e).__name__}: {e}")
                if self.pc_socket:
                    try:
                        self.pc_socket.close()
                    except Exception:
                        pass
                    self.pc_socket = None
                if attempt < self._max_connection_attempts - 1:
                    time.sleep(0.5)

        print(f"[TCP] ✗ Failed to connect after {self._max_connection_attempts} attempts")
        return False

    def _recv_exact(self, num_bytes: int) -> Optional[bytes]:
        """
        Receive exactly num_bytes from socket.

        Args:
            num_bytes: Number of bytes to receive

        Returns:
            bytes if successful, None on error or disconnect
        """
        data = bytearray()
        while len(data) < num_bytes:
            try:
                rx_len = num_bytes - len(data)
                chunk = self.pc_socket.recv(rx_len)
                if not chunk:
                    print("[TCP] Connection closed by server (no data received)")
                    return None
                data.extend(chunk)
                print(f"[TCP] Received {len(chunk)}/{rx_len} bytes")
            except socket.timeout:
                print(f"[TCP] Timeout receiving data (got {len(data)}/{num_bytes} bytes)")
                return None
            except Exception as e:
                print(f"[TCP] Error receiving data: {e}")
                return None

        return bytes(data)

    def run(self) -> None:
        """Main reception loop - wait for commands and streaming frames."""
        # Establish connection
        if not self._connect_with_retry():
            error_msg = f"Failed to connect to {self.cam_address}:{self.cam_port} (TCP)"
            print(f"[TCP] {error_msg}")
            self.connection_error.emit(error_msg)
            return

        self.running = True
        self.streaming = False
        frames_received = 0

        try:
            while self.running:
                # If not streaming, just keep connection alive and wait
                if not self.streaming:
                    # In future: could receive commands here
                    # For now, we'll wait for frames to start coming from server
                    time.sleep(0.1)
                    continue

                # Streaming is active: receive frame
                # Step 1: Receive 3-byte frame start marker
                print("[TCP] Waiting for frame start marker (3 bytes)...")
                header_bytes = self._recv_exact(3)
                if (header_bytes is None) or (len(header_bytes) < 3):
                    error_msg = "Failed to receive complete frame start marker"
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    continue
                if header_bytes != b'\xFF\xAA\x01':
                    error_msg = f"Invalid frame start marker: {header_bytes.hex()}. Expected FF AA 01."
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    continue
                print(f'[TCP] Received frame start marker: {header_bytes.hex()}')

                # Step 2: Receive 4-byte frame size (little-endian)
                size_bytes = self._recv_exact(4)
                if size_bytes is None:
                    error_msg = "Failed to receive frame size"
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break

                print(f"[TCP] Received frame size bytes: {size_bytes.hex()}")
                frame_size = struct.unpack('<I', size_bytes)[0]
                print(f"[TCP] Frame size: {frame_size} bytes")

                # Validate frame size
                if frame_size == 0:
                    print("[TCP] WARNING: Frame size is 0, skipping")
                    continue

                if frame_size > self._max_frame_size:
                    error_msg = f"Frame size {frame_size} exceeds max {self._max_frame_size}"
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break

                # Step 3: Receive frame data (exact number of bytes)
                print(f"[TCP] Receiving {frame_size} bytes of frame data...")
                frame_data = self._recv_exact(frame_size)

                if frame_data is None:
                    error_msg = "Failed to receive frame data"
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break

                if len(frame_data) != frame_size:
                    error_msg = f"Frame size mismatch: expected {frame_size}, got {len(frame_data)}"
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break

                # Step 4: Receive 2-byte frame end marker
                footer = self._recv_exact(2)
                if (footer is None) or (len(footer) < 2):
                    error_msg = "Failed to receive frame end marker"
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break
                if footer != b'\xFF\xBB':
                    error_msg = f"Invalid frame end marker: {footer.hex()}. Expected FF BB."
                    print(f"[TCP] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break
                print(f'[TCP] Received frame end marker: {footer.hex()}')

                # Step 5: Emit the complete frame
                frames_received += 1
                print(f"[TCP] ✓ Frame {frames_received} received successfully ({len(frame_data)} bytes)")
                self.command_receiving_signal.emit(frame_data)

        finally:
            self.stop()

    def start_streaming(self) -> None:
        """Enable frame reception (server should start sending frames after this)."""
        self.streaming = True
        print("[TCP] Streaming enabled - ready to receive frames")

    def stop_streaming(self) -> None:
        """Disable frame reception."""
        self.streaming = False
        print("[TCP] Streaming disabled")

    def send_command(self, hex_str: str) -> None:
        """
        Send hexadecimal command string to camera.

        Args:
            hex_str: Hexadecimal command string, e.g., '55 0F AA' or '09 01' for start stream
        """
        try:
            if not self.pc_socket or not self.running:
                print("[TCP] Not connected or already stopped")
                return

            data = bytes.fromhex(hex_str.replace(" ", ""))
            self.pc_socket.send(data)
            print(f"[TCP] Sent command: {data}")
            
            # If this is the start stream command, enable streaming
            if data == b'\x91':
                self.start_streaming()
            # If this is the stop stream command, disable streaming
            elif data == b'\x09\x02':
                self.stop_streaming()
                
        except Exception as e:
            print(f"[TCP] Failed to send command: {e}")

    def stop(self) -> None:
        """Stop the socket client and close connection."""
        self.running = False
        self.streaming = False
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
            'streaming': self.streaming,
            'protocol': 'TCP (Bidirectional Frame + Command)'
        }



