#!/usr/bin/env python3
"""
Abstract base class for socket clients (TCP/UDP).
Defines the common interface for all socket-based communication protocols.
"""

from abc import abstractmethod
from typing import Optional
from PyQt5.QtCore import QObject, pyqtSignal


class BaseSocketClient(QObject):
    """
    Abstract base class for socket clients.
    
    Defines the common interface for TCP, UDP, and other socket-based protocols.
    Subclasses implement protocol-specific connection, frame parsing, and reception logic.
    
    Note: Uses QObject's metaclass directly (not ABC) to avoid metaclass conflicts.
    Abstract methods are enforced via documentation and runtime checks if needed.
    """

    command_receiving_signal = pyqtSignal(bytes)
    stop_signal = pyqtSignal()
    connection_error = pyqtSignal(str)
    stats_signal = pyqtSignal(str)  # For stats logging to GUI

    def __init__(self, cam_address: str, cam_port: int, local_port: int):
        """
        Initialize base socket client.

        Args:
            cam_address: Camera IP address
            cam_port: Camera port (TCP or UDP)
            local_port: Local port (used by UDP, ignored by TCP)
        """
        super().__init__()
        self.cam_address = cam_address
        self.cam_port = cam_port
        self.local_port = local_port
        self.running = False
        self.stop_signal.connect(self.stop)

    @abstractmethod
    def run(self) -> None:
        """
        Main reception loop.
        
        Subclasses must implement protocol-specific frame reception.
        This runs in a QThread and should continuously receive frames
        until self.running becomes False.
        """
        pass

    @abstractmethod
    def send_command(self, hex_str: str) -> None:
        """
        Send hexadecimal command string to camera.

        Args:
            hex_str: Hexadecimal command string, e.g., '55 0F AA' or '09 01'
        """
        pass

    @abstractmethod
    def stop(self) -> None:
        """
        Stop the socket client and close connection.
        
        Subclasses must clean up socket resources.
        """
        pass

    @abstractmethod
    def get_connection_info(self) -> dict:
        """
        Get current connection information.

        Returns:
            dict: Connection details (address, port, status, etc.)
        """
        pass

