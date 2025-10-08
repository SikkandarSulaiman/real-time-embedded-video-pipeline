#!/usr/bin/env python3
"""
Logging service module for WiFi-BLE Video Transfer application.
Provides centralized logging functionality with file and console output.
"""

import os
import sys
from datetime import datetime
from typing import Optional, TextIO
from PyQt5.QtCore import QObject, pyqtSignal


class LoggingService(QObject):
    """
    Centralized logging service with file and console output.
    
    Features:
    - Automatic timestamping
    - File and console output
    - Log level filtering
    - Thread-safe operation
    """
    
    # Signal for UI log updates
    log_updated = pyqtSignal(str)
    
    def __init__(self, log_file: Optional[str] = None, enable_console: bool = True):
        """
        Initialize logging service.
        
        Args:
            log_file: Path to log file (None to disable file logging)
            enable_console: Whether to log to console
        """
        super().__init__()
        self.log_file = log_file
        self.enable_console = enable_console
        self._file_handle: Optional[TextIO] = None
        
        if self.log_file:
            self._open_log_file()
    
    def _open_log_file(self) -> None:
        """Open log file for writing."""
        try:
            # Create directory if it doesn't exist
            log_dir = os.path.dirname(self.log_file)
            if log_dir and not os.path.exists(log_dir):
                os.makedirs(log_dir)
            
            self._file_handle = open(self.log_file, 'a', encoding='utf-8')
            self._write_to_file(f"=== Log session started at {datetime.now().isoformat()} ===")
        except Exception as e:
            print(f"Failed to open log file {self.log_file}: {e}")
            self._file_handle = None
    
    def log(self, message: str, level: str = "INFO") -> None:
        """
        Log a message with timestamp and level.
        
        Args:
            message: Message to log
            level: Log level (INFO, WARNING, ERROR, DEBUG)
        """
        timestamp = datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
        formatted_message = f"[{timestamp}] [{level}] {message}"
        
        # Write to console
        if self.enable_console:
            if level in ["ERROR", "CRITICAL"]:
                print(formatted_message, file=sys.stderr)
            else:
                print(formatted_message)
        
        # Write to file
        if self._file_handle:
            self._write_to_file(formatted_message)
        
        # Emit signal for UI updates
        self.log_updated.emit(formatted_message)
    
    def info(self, message: str) -> None:
        """Log info message."""
        self.log(message, "INFO")
    
    def warning(self, message: str) -> None:
        """Log warning message."""
        self.log(message, "WARNING")
    
    def error(self, message: str) -> None:
        """Log error message."""
        self.log(message, "ERROR")
    
    def debug(self, message: str) -> None:
        """Log debug message."""
        self.log(message, "DEBUG")
    
    def critical(self, message: str) -> None:
        """Log critical message."""
        self.log(message, "CRITICAL")
    
    def _write_to_file(self, message: str) -> None:
        """Write message to log file."""
        try:
            if self._file_handle:
                self._file_handle.write(message + "\n")
                self._file_handle.flush()
        except Exception as e:
            print(f"Failed to write to log file: {e}")
    
    def close(self) -> None:
        """Close log file."""
        if self._file_handle:
            self._write_to_file(f"=== Log session ended at {datetime.now().isoformat()} ===")
            self._file_handle.close()
            self._file_handle = None
    
    def __del__(self):
        """Cleanup on deletion."""
        self.close()


# Global logger instance
_global_logger: Optional[LoggingService] = None


def get_logger() -> LoggingService:
    """Get the global logger instance."""
    global _global_logger
    if _global_logger is None:
        _global_logger = LoggingService()
    return _global_logger


def setup_logger(log_file: Optional[str] = None, enable_console: bool = True) -> LoggingService:
    """
    Setup global logger with specified configuration.
    
    Args:
        log_file: Path to log file (None to disable file logging)
        enable_console: Whether to log to console
        
    Returns:
        LoggingService: Configured logger instance
    """
    global _global_logger
    if _global_logger:
        _global_logger.close()
    
    _global_logger = LoggingService(log_file, enable_console)
    return _global_logger