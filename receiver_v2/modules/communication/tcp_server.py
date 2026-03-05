#!/usr/bin/env python3
"""
TCP socket communication module for WiFi-BLE Video Transfer application.
Handles TCP communication with camera devices using frame size protocol.

Protocol (SERVER MODE - PC acts as TCP server, nRF acts as TCP client):
  1. PC binds to local port and listens for incoming connections
  2. nRF (camera) connects to PC when ready
  3. PC accepts connection and receives frames
  4. Frame format from nRF: [4-byte size (little-endian)][frame_data]
  5. PC can send commands back to nRF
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

FRAME_HEADER_SIZE = 3  # 3 bytes for frame size

class TcpServer(BaseSocketClient):
    """
    TCP socket server for communication with camera devices.
    
    Server flow (PC acts as SERVER, nRF acts as CLIENT):
    1. On WiFi Connect: Bind to local port and listen for connections
    2. Wait for nRF camera to connect
    3. Accept connection and start receiving frames IMMEDIATELY
    4. Frame protocol: 4-byte size (little-endian, uint32_t) + frame_data
    5. Can send commands back to nRF
    """

    def __init__(self, bind_address: str = '0.0.0.0',
                 cam_port: int = DEFAULT_CAM_PORT,
                 local_port: int = DEFAULT_LOCAL_PORT):
        """
        Initialize TCP socket server.

        Args:
            bind_address: Local IP address to bind to (default: '0.0.0.0' for all interfaces)
            cam_port: Not used (kept for backward compatibility)
            local_port: Local port to bind and listen on
        """
        super().__init__(bind_address, cam_port, local_port)

        self.bind_address = bind_address
        self.server_socket: Optional[socket.socket] = None
        self.pc_socket: Optional[socket.socket] = None  # Client connection from nRF
        self.streaming = True  # Always stream once connected

        self._max_frame_size = MAX_FRAME_SIZE
        self._accept_timeout = 30.0  # 30 seconds to wait for nRF connection
        self._throughput_window_start = time.time()
        self._throughput_window_bytes = 0

    def _update_throughput(self, byte_count: int) -> None:
        """Update 1-second throughput window and print inline."""
        if byte_count <= 0:
            return

        self._throughput_window_bytes += byte_count
        now = time.time()
        elapsed = now - self._throughput_window_start

        if elapsed >= 1.0:
            kbps = (self._throughput_window_bytes * 8.0) / (elapsed * 1000.0)
            print(
                f"[TCP Throughput] {kbps:.2f} kbps "
                f"({self._throughput_window_bytes} bytes/{elapsed:.2f}s)"
            )
            self._throughput_window_start = now
            self._throughput_window_bytes = 0

    def _bind_and_listen(self) -> bool:
        """
        Bind to local port and start listening for nRF camera connection.

        Returns:
            bool: True if bind successful, False otherwise
        """
        try:
            self.server_socket = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            self.server_socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            
            # Bind to specified address on the local port
            self.server_socket.bind((self.bind_address, self.local_port))
            self.server_socket.listen(1)  # Only need 1 connection (nRF camera)
            self.server_socket.settimeout(self._accept_timeout)
            
            print(f"[TCP Server] ✓ Listening on {self.bind_address}:{self.local_port}, waiting for nRF camera to connect...")
            return True
            
        except Exception as e:
            print(f"[TCP Server] ✗ Failed to bind/listen: {type(e).__name__}: {e}")
            if self.server_socket:
                try:
                    self.server_socket.close()
                except Exception:
                    pass
                self.server_socket = None
            return False

    def _accept_connection(self) -> bool:
        """
        Wait for and accept nRF camera connection.

        Returns:
            bool: True if connection accepted, False otherwise
        """
        try:
            print(f"[TCP Server] Waiting for nRF camera to connect (timeout: {self._accept_timeout}s)...")
            self.pc_socket, client_address = self.server_socket.accept()
            self.pc_socket.settimeout(5.0)  # 5 second timeout for recv operations
            self._throughput_window_start = time.time()
            self._throughput_window_bytes = 0
            
            print(f"[TCP Server] ✓ Camera connected from {client_address[0]}:{client_address[1]}")
            return True
            
        except socket.timeout:
            print(f"[TCP Server] ✗ Timeout waiting for camera connection")
            return False
        except Exception as e:
            print(f"[TCP Server] ✗ Failed to accept connection: {type(e).__name__}: {e}")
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
                self._update_throughput(len(chunk))
                print(f"[TCP] Received {len(chunk)}/{rx_len} bytes")
            except socket.timeout:
                print(f"[TCP] Timeout receiving data (got {len(data)}/{num_bytes} bytes)")
                return None
            except Exception as e:
                print(f"[TCP] Error receiving data: {e}")
                return None

        return bytes(data)

    def run(self) -> None:
        """Main reception loop - bind, listen, accept, then receive frames."""
        # Step 1: Bind and listen
        if not self._bind_and_listen():
            error_msg = f"Failed to bind/listen on port {self.local_port} (TCP)"
            print(f"[TCP Server] {error_msg}")
            self.connection_error.emit(error_msg)
            return

        # Step 2: Accept connection from nRF camera
        if not self._accept_connection():
            error_msg = f"Failed to accept camera connection (TCP)"
            print(f"[TCP Server] {error_msg}")
            self.connection_error.emit(error_msg)
            self.stop()
            return

        self.running = True
        self.streaming = True
        frames_received = 0

        try:
            while self.running and self.streaming:
                # Frame protocol: 4-byte size (little-endian) + frame_data
                # Step 1: Receive 4-byte frame size (uint32_t from nRF)
                print("[TCP Server] Waiting for frame size (4 bytes)...")
                size_bytes = self._recv_exact(FRAME_HEADER_SIZE)

                if size_bytes is None:
                    print("[TCP Server] Failed to receive frame size")
                    break

                print(f"[TCP Server] Received frame size bytes: " + ' '.join(f'{b:02X}' for b in size_bytes))
                
                # Convert 4-byte little-endian to integer (matches nRF uint32_t)
                frame_size = int.from_bytes(size_bytes, byteorder='big', signed=False)
                print(f"[TCP Server] Expecting Frame size: {frame_size} bytes")

                # Validate frame size
                if frame_size == 0:
                    print("[TCP Server] WARNING: Frame size is 0, skipping")
                    continue

                if frame_size > self._max_frame_size:
                    error_msg = f"Frame size {frame_size} exceeds max {self._max_frame_size}"
                    print(f"[TCP Server] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break

                # Step 2: Receive frame data (exact number of bytes)
                print(f"[TCP Server] Receiving {frame_size} bytes of frame data...")
                frame_data = self._recv_exact(frame_size)

                if frame_data is None:
                    error_msg = "Failed to receive frame data"
                    print(f"[TCP Server] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break

                if len(frame_data) != frame_size:
                    error_msg = f"Frame size mismatch: expected {frame_size}, got {len(frame_data)}"
                    print(f"[TCP Server] {error_msg}")
                    self.connection_error.emit(error_msg)
                    break

                print(''.join(f"{b:02X} " for b in frame_data[:10]))
                print(''.join(f"{b:02X} " for b in frame_data[-20:]))

                # Step 3: Emit the complete frame
                frames_received += 1
                print(f"[TCP Server] ✓ Frame {frames_received} received successfully ({len(frame_data)} bytes)")
                self.command_receiving_signal.emit(frame_data)

        finally:
            self.stop()

    def send_command(self, hex_str: str) -> None:
        """
        Send hexadecimal command string to camera.

        Args:
            hex_str: Hexadecimal command string, e.g., '55 0F AA'
        """
        try:
            if not self.pc_socket or not self.running:
                print("[TCP Server] Not connected or already stopped")
                return

            data = bytes.fromhex(hex_str.replace(" ", ""))
            self.pc_socket.send(data)
            print(f"[TCP Server] Sent command to nRF: {hex_str}")
                
        except Exception as e:
            print(f"[TCP Server] Failed to send command: {e}")

    def stop(self) -> None:
        """Stop the socket server and close connections."""
        self.running = False
        self.streaming = False
        
        # Close client socket (nRF connection)
        try:
            if self.pc_socket:
                self.pc_socket.close()
                print("[TCP Server] Client socket closed")
        except Exception:
            pass
        self.pc_socket = None
        
        # Close server socket (listening socket)
        try:
            if self.server_socket:
                self.server_socket.close()
                print("[TCP Server] Server socket closed")
        except Exception:
            pass
        self.server_socket = None

    def get_connection_info(self) -> dict:
        """Get current connection information."""
        return {
            'local_port': self.local_port,
            'running': self.running,
            'streaming': self.streaming,
            'protocol': 'TCP Server (nRF connects to PC)'
        }




