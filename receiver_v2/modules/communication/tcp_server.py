#!/usr/bin/env python3
"""
TCP socket communication module for WiFi-BLE Video Transfer application.
Handles TCP communication with camera devices using 20KB chunk protocol.

Protocol (SERVER MODE - PC acts as TCP server, nRF acts as TCP client):
  1. PC binds to local port and listens for incoming connections
  2. nRF (camera) connects to PC when ready
  3. PC accepts connection and receives frames
  4. Frame format from nRF: Continuous stream of 20KB chunks
  5. PC searches for JPEG markers (SOI: 0xFF 0xD8, EOI: 0xFF 0xD9) in accumulated buffer
  6. Valid JPEG extracted and buffer cleared to avoid storing displayed images
"""

import socket
import struct
import time
from typing import Optional
from PyQt5.QtCore import pyqtSignal
import cv2
import numpy as np

from .base_socket_client import BaseSocketClient
from ..config import (
    DEFAULT_CAM_ADDRESS, DEFAULT_CAM_PORT, DEFAULT_LOCAL_PORT,
    MAX_FRAME_SIZE
)


# Reception configuration
CHUNK_SIZE = 20480  # 20KB per receive
MAX_BUFFER_SIZE = 10 * CHUNK_SIZE  # 200KB max accumulation

# JPEG markers
JPEG_SOI = b'\xFF\xD8'  # Start of Image
JPEG_EOI = b'\xFF\xD9'  # End of Image


class TcpServer(BaseSocketClient):
    """
    TCP socket server for communication with camera devices.
    
    Server flow (PC acts as SERVER, nRF acts as CLIENT):
    1. On WiFi Connect: Bind to local port and listen for connections
    2. Wait for nRF camera to connect
    3. Accept connection and start receiving 20KB chunks
    4. Accumulate chunks and search for JPEG markers
    5. Extract valid JPEGs and clear buffer after each frame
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
        
        # Reception buffer for frame accumulation
        self._rx_buffer = bytearray()
        self._total_bytes_received = 0
        self._frames_extracted = 0
        self._chunk_times = []
        self._chunk_count = 0
        self._start_time = None
        self._last_stats_time = None
        self._bytes_since_stats = 0
        self._frames_since_stats = 0
        self._last_frame_time = None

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
                    print("[TCP Server] Connection closed by client (no data received)")
                    return None
                data.extend(chunk)
            except socket.timeout:
                print(f"[TCP Server] Timeout receiving data (got {len(data)}/{num_bytes} bytes)")
                return None
            except Exception as e:
                print(f"[TCP Server] Error receiving data: {e}")
                return None

        return bytes(data)

    def _receive_chunk(self) -> bool:
        """
        Receive one 20KB chunk and add to buffer.
        
        Returns:
            bool: True if chunk received, False on error or disconnect
        """
        start_time = time.perf_counter()
        chunk = self._recv_exact(CHUNK_SIZE)
        rx_time = time.perf_counter() - start_time
        
        if chunk is None:
            return False
        
        self._rx_buffer.extend(chunk)
        self._total_bytes_received += len(chunk)
        self._chunk_count += 1
        self._bytes_since_stats += len(chunk)
        self._chunk_times.append(rx_time)
        
        # Keep only last 100 chunk times for rolling average
        if len(self._chunk_times) > 100:
            self._chunk_times.pop(0)
        
        # Enforce buffer limit to prevent unbounded growth
        if len(self._rx_buffer) > MAX_BUFFER_SIZE:
            excess = len(self._rx_buffer) - MAX_BUFFER_SIZE
            del self._rx_buffer[:excess]
            print(f"[TCP Server] Buffer overflow: dropped {excess} bytes (buffer now {len(self._rx_buffer)} bytes)")
        
        return True

    def _extract_jpeg_frame(self) -> Optional[bytes]:
        """
        Extract next valid JPEG frame from buffer with validation.
        Searches for SOI (0xFF 0xD8) and EOI (0xFF 0xD9) markers and validates JPEG.
        
        Returns:
            bytes: Valid JPEG data if found and validated, None otherwise
        """
        while True:
            # Find JPEG start marker
            soi_idx = self._rx_buffer.find(JPEG_SOI)
            if soi_idx == -1:
                return None  # No JPEG start found
            
            # Find JPEG end marker (after start)
            eoi_idx = self._rx_buffer.find(JPEG_EOI, soi_idx + 2)
            if eoi_idx == -1:
                return None  # Incomplete JPEG
            
            # Extract candidate JPEG (including markers)
            jpeg_data = bytes(self._rx_buffer[soi_idx:eoi_idx + 2])
            jpeg_size = len(jpeg_data)
            
            # Sanity check: JPEG should be reasonable size (1KB to 20KB for our application)
            if jpeg_size < 1024 or jpeg_size > 20480:
                # Invalid size - skip this SOI and search for next one
                del self._rx_buffer[:soi_idx + 2]
                continue
            
            # Validate by attempting to decode
            try:
                img_array = np.frombuffer(jpeg_data, dtype=np.uint8)
                image = cv2.imdecode(img_array, cv2.IMREAD_COLOR)
                
                if image is not None:
                    # Valid JPEG - clear buffer up to and including this image
                    del self._rx_buffer[:eoi_idx + 2]
                    self._frames_extracted += 1
                    self._frames_since_stats += 1
                    return jpeg_data
                else:
                    # Decode failed - skip this SOI/EOI pair and search for next
                    del self._rx_buffer[:soi_idx + 2]
                    continue
                    
            except Exception:
                # Decode exception - skip this SOI/EOI pair
                del self._rx_buffer[:soi_idx + 2]
                continue

    def run(self) -> None:
        """Main reception loop - bind, listen, accept, then receive chunks and extract frames."""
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
        
        # Reset buffer state
        self._rx_buffer.clear()
        self._total_bytes_received = 0
        self._frames_extracted = 0
        self._chunk_times.clear()
        self._chunk_count = 0
        self._start_time = time.perf_counter()
        self._last_stats_time = time.perf_counter()
        self._bytes_since_stats = 0
        self._frames_since_stats = 0
        self._last_frame_time = None

        try:
            while self.running and self.streaming:
                # Receive one 20KB chunk
                if not self._receive_chunk():
                    break
                
                # Try to extract a valid JPEG frame from buffer
                jpeg_frame = self._extract_jpeg_frame()
                
                if jpeg_frame is not None:
                    # Emit the complete JPEG frame
                    self.command_receiving_signal.emit(jpeg_frame)
                
                # Print throughput stats every 500ms
                now = time.perf_counter()
                elapsed_since_stats = now - self._last_stats_time
                if elapsed_since_stats >= 0.5:  # 500ms window
                    # Instantaneous FPS from last 500ms
                    instantaneous_fps = self._frames_since_stats / elapsed_since_stats if elapsed_since_stats > 0 else 0
                    
                    # Instantaneous throughput from last 500ms
                    instantaneous_throughput_kbps = (self._bytes_since_stats * 8) / (elapsed_since_stats * 1000)
                    
                    # Cumulative averages since start
                    total_elapsed = now - self._start_time
                    avg_fps = self._frames_extracted / total_elapsed if total_elapsed > 0 else 0
                    avg_throughput_kbps = (self._total_bytes_received * 8) / (total_elapsed * 1000) if total_elapsed > 0 else 0
                    
                    # Average 20KB chunk RX time
                    avg_chunk_time = sum(self._chunk_times) / len(self._chunk_times) if self._chunk_times else 0
                    
                    stats_msg = (f"[TCP] Frames: {self._frames_extracted} | " 
                                 f"FPS: {instantaneous_fps:.1f} | Throughput: {instantaneous_throughput_kbps:.0f} kbps | "
                                 f"20KB RX: {avg_chunk_time*1000:.2f} ms")
                    
                    # Emit to GUI log
                    self.stats_signal.emit(stats_msg)
                    
                    self._bytes_since_stats = 0
                    self._frames_since_stats = 0
                    self._last_stats_time = now

        except Exception as e:
            error_msg = f"Reception error: {type(e).__name__}: {e}"
            print(f"[TCP Server] {error_msg}")
            self.connection_error.emit(error_msg)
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
        
        # Clear buffer
        self._rx_buffer.clear()
        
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
        avg_chunk_time = sum(self._chunk_times) / len(self._chunk_times) if self._chunk_times else 0
        return {
            'local_port': self.local_port,
            'running': self.running,
            'streaming': self.streaming,
            'protocol': 'TCP Server (20KB chunks, JPEG marker extraction)',
            'buffer_size': len(self._rx_buffer),
            'frames_extracted': self._frames_extracted,
            'total_bytes': self._total_bytes_received,
            'chunk_count': self._chunk_count,
            'avg_chunk_rx_ms': avg_chunk_time * 1000
        }




