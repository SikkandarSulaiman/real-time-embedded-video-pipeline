#!/usr/bin/env python3
"""
Main UI module for WiFi-BLE Video Transfer application.
Contains the main application window and UI logic.
"""

import os
import sys
import configparser
from datetime import datetime
from typing import Optional
from io import BytesIO

from PIL import Image
from PyQt5.QtCore import QThread, Qt
from PyQt5.QtGui import QIcon, QPixmap, QImage, QDoubleValidator
from PyQt5.QtWidgets import (
    QMainWindow, QWidget, QVBoxLayout, QHBoxLayout, QGridLayout,
    QSplitter, QGroupBox, QLabel, QLineEdit, QPushButton, QPlainTextEdit,
    QMessageBox, QApplication
)

from ..config import image_config
from ..config import DEBUG_FRAME_FILENAME
from ..core.image_processing import ImageProcessor
from ..communication.udp_client import SocketClient
from ..communication.tcp_client import TcpClient
from ..communication.ble_client import BLEWorker, BLE_AVAILABLE
from ..communication.camera_protocol import CameraDataProcessor
from ..ui.components import AspectRatioLabel
from ..services.logging_service import LoggingService
from .. import __version__


class WifiCamHostGUI(QMainWindow):
    """
    Main application window for WiFi-BLE Camera Host.
    
    Features:
    - WiFi UDP communication with camera
    - BLE communication with Nordic device
    - Real-time image display with aspect ratio preservation
    - Logging to file and console
    - Transmission power control
    - RSSI monitoring
    """
    
    def __init__(self):
        """Initialize the main GUI window."""
        super().__init__()
        self.setWindowTitle(f"WiFi/BLE Camera Host v{__version__}")
        self.resize(1180, 780)
        self.setWindowIcon(QIcon("icon.png"))

        # Load configuration
        self.config = configparser.ConfigParser()
        self.config.read('config.ini')
        target_ip = self.config.get('DEFAULT', 'TargetIP', fallback='192.168.1.1')
        target_port = int(self.config.get('DEFAULT', 'TargetPort', fallback='60010'))
        self.target_server = (target_ip, target_port)
        
        # Load image format from config
        self.image_format = self.config.get('DEFAULT', 'ImageFormat', fallback='RGB565').upper()
        if self.image_format not in ['RGB565', 'JPEG']:
            self.image_format = 'RGB565'
        
        # Load WiFi protocol from config
        self.wifi_protocol = self.config.get('DEFAULT', 'WiFiProtocol', fallback='TCP').upper()
        if self.wifi_protocol not in ['TCP', 'UDP']:
            self.wifi_protocol = 'TCP'

        # Initialize components
        self.client: Optional[SocketClient] = None
        self.socket_thread: Optional[QThread] = None
        self.ble_thread: Optional[QThread] = None
        self.ble_worker: Optional[BLEWorker] = None
        self.camera = CameraDataProcessor()
        
        # Logging
        self.logger = LoggingService()
        self._is_logging = False
        self._log_fp: Optional[open] = None
        self._log_path: Optional[str] = None

        # Build UI and start services
        self._build_ui()
        self._start_ble_auto()
        self._setup_logo_in_statusbar()

    def _setup_logo_in_statusbar(self) -> None:
        """Setup logo in the status bar."""
        self._logo_label = QLabel()
        self._logo_label.setScaledContents(True)
        self._logo_label.setFixedHeight(28)
        
        pm = self._load_logo_pixmap()
        if not pm.isNull():
            # Maintain aspect ratio: calculate width based on height
            w = int(pm.width() * (28 / max(1, pm.height())))
            self._logo_label.setFixedWidth(max(28, w))
            self._logo_label.setPixmap(pm)
        
        self.statusBar().addPermanentWidget(self._logo_label, 0)

    def _load_logo_pixmap(self) -> QPixmap:
        """Load logo pixmap from various locations."""
        desktop = os.path.expanduser("~/Desktop")
        candidates = [
            os.path.join(desktop, "DARE LAB Logo.jpg"),
            os.path.join(desktop, "DARE_LAB_Logo.jpg"),
            os.path.join(desktop, "DARE.jpg"),
            os.path.join(desktop, "logo.jpg"),
            "/mnt/data/DARE LAB Logo.jpg",
        ]
        
        for path in candidates:
            if os.path.exists(path):
                pm = QPixmap(path)
                if not pm.isNull():
                    return pm
        return QPixmap()

    def _build_ui(self) -> None:
        """Build the main user interface."""
        main = QWidget()
        root = QVBoxLayout(main)
        root.setContentsMargins(10, 10, 10, 10)
        root.setSpacing(8)

        splitter = QSplitter(Qt.Horizontal)
        splitter.setHandleWidth(6)
        root.addWidget(splitter)

        # Left panel: Video display
        left = QWidget()
        lyt = QVBoxLayout(left)
        lyt.setContentsMargins(0, 0, 0, 0)
        lyt.setSpacing(6)

        self.video_label = AspectRatioLabel("Video/Image will show here!")
        self.video_label.setStyleSheet("background:#222; color:#ddd; border-radius:6px;")
        self.video_label.setMinimumSize(320, 240)
        
        # Set aspect ratio options (uncomment one to use):
        # Common aspect ratios:
        # self.video_label.set_fixed_aspect_ratio(16/9)   # 16:9 widescreen
        self.video_label.set_fixed_aspect_ratio(4/3)    # 4:3 standard
        # self.video_label.set_fixed_aspect_ratio(320/240) # Current RGB565 format (4:3)
        # self.video_label.set_fixed_aspect_ratio(1.0)    # 1:1 square
        
        lyt.addWidget(self.video_label)
        splitter.addWidget(left)

        # Right panel: Controls
        right = QWidget()
        rlyt = QVBoxLayout(right)
        rlyt.setContentsMargins(0, 0, 0, 0)
        rlyt.setSpacing(8)

        # WiFi section
        rlyt.addWidget(self._create_wifi_section())
        
        # BLE section
        rlyt.addWidget(self._create_ble_section())
        
        # Log section
        rlyt.addWidget(self._create_log_section())
        
        rlyt.addStretch(1)
        splitter.addWidget(right)
        
        # Set splitter proportions
        splitter.setStretchFactor(0, 3)  # Left panel wider
        splitter.setStretchFactor(1, 2)  # Right panel narrower

        self.setCentralWidget(main)

    def _create_wifi_section(self) -> QGroupBox:
        """Create WiFi control section."""
        wifi_box = QGroupBox("Wi-Fi Receiver")
        wifi_box.setStyleSheet("QGroupBox{font-weight:600;}")
        wlyt = QGridLayout(wifi_box)
        wlyt.setHorizontalSpacing(6)
        wlyt.setVerticalSpacing(6)
        wlyt.setContentsMargins(8, 10, 8, 8)

        lbl_addr = QLabel("Target WiFi Camera Address")
        self.target_server_entry = QLineEdit(f"{self.target_server[0]}:{self.target_server[1]}")
        self.target_server_entry.setPlaceholderText("ip:port")
        self.target_server_entry.textChanged.connect(self._update_target_server)
        self.target_server_entry.setClearButtonEnabled(True)

        btn_wifi_connect = QPushButton("Wi-Fi Connect")
        btn_wifi_connect.clicked.connect(self._on_wifi_connect_clicked)
        btn_wifi_disconnect = QPushButton("Wi-Fi Disconnect")
        btn_wifi_disconnect.clicked.connect(self._on_wifi_disconnect_clicked)

        wlyt.addWidget(lbl_addr, 0, 0, 1, 2)
        wlyt.addWidget(self.target_server_entry, 1, 0, 1, 2)
        wlyt.addWidget(btn_wifi_connect, 2, 0, 1, 1)
        wlyt.addWidget(btn_wifi_disconnect, 2, 1, 1, 1)

        return wifi_box

    def _create_ble_section(self) -> QGroupBox:
        """Create BLE control section."""
        ble_box = QGroupBox("BLE Control")
        ble_box.setStyleSheet("QGroupBox{font-weight:600;}")
        blyt = QGridLayout(ble_box)
        blyt.setHorizontalSpacing(6)
        blyt.setVerticalSpacing(6)
        blyt.setContentsMargins(8, 10, 8, 8)

        self.btn_ble_connect = QPushButton("BLE Connect")
        self.btn_ble_connect.clicked.connect(self._on_ble_connect_clicked)

        # TXP control toggle button
        self.btn_txp = QPushButton("TXP control OFF")
        self.btn_txp.setCheckable(True)
        self.btn_txp.setEnabled(False)
        self.btn_txp.toggled.connect(self._on_txp_toggled)

        # BLE command input
        self.ble_cmd_edit = QLineEdit()
        self.ble_cmd_edit.setPlaceholderText("Hex bytes, e.g. 0x09 0x01 (Enable Wi-Fi streaming)")
        self.ble_cmd_edit.returnPressed.connect(self._on_ble_send_cmd)
        btn_send = QPushButton("Send")
        btn_send.clicked.connect(self._on_ble_send_cmd)

        # RSSI label
        self.lbl_rssi = QLabel("RSSI: — dBm")
        self.lbl_rssi.setAlignment(Qt.AlignLeft)

        # BBox input
        self.edit_bbox_x = QLineEdit("66.0")
        self.edit_bbox_x.setPlaceholderText("BBox X (float)")
        self.edit_bbox_y = QLineEdit("66.0")
        self.edit_bbox_y.setPlaceholderText("BBox Y (float)")
        self.edit_bbox_x.setValidator(QDoubleValidator())
        self.edit_bbox_y.setValidator(QDoubleValidator())

        btn_send_bbox = QPushButton("Send BBox")
        btn_send_bbox.clicked.connect(self._on_send_bbox_clicked)

        # Layout
        blyt.addWidget(self.btn_ble_connect, 0, 0, 1, 2)
        blyt.addWidget(self.btn_txp, 1, 0, 1, 2)
        blyt.addWidget(self.ble_cmd_edit, 2, 0, 1, 1)
        blyt.addWidget(btn_send, 2, 1, 1, 1)
        blyt.addWidget(self.lbl_rssi, 3, 0, 1, 2)
        blyt.addWidget(self.edit_bbox_x, 4, 0, 1, 1)
        blyt.addWidget(self.edit_bbox_y, 4, 1, 1, 1)
        blyt.addWidget(btn_send_bbox, 5, 0, 1, 2)

        return ble_box

    def _create_log_section(self) -> QGroupBox:
        """Create log section."""
        log_box = QGroupBox("Log")
        log_box.setStyleSheet("QGroupBox{font-weight:600;}")
        lbox = QVBoxLayout(log_box)
        lbox.setContentsMargins(8, 10, 8, 8)
        lbox.setSpacing(6)

        width, height = image_config.dimensions
        expected_size = image_config.expected_rgb565_size
        
        format_msg = "RGB565" if self.image_format == 'RGB565' else "JPEG"
        protocol_msg = self.wifi_protocol
        self.log_text = QPlainTextEdit(
            f"WiFi/BLE Camera Host v{__version__} - {format_msg} Image Receiver Ready!\n"
            f"Image Format: {format_msg} | WiFi Protocol: {protocol_msg}\n"
            f"Expected size: {expected_size} bytes (RGB565: {width}x{height})\n"
            "BLE commands to control streaming:\n  0x09 0x01 -> Wi-Fi Active\n  0x02 0x01 -> BLE Active\n"
            "TXP control: Fixed target 400000 bps, sends 0x07 <desired_txp> every second\n"
            "RSSI: Read once per second after connection and displayed on the right.\n"
            "Logging: Click Start/Stop to save logs to desktop.\n"
        )
        self.log_text.setReadOnly(True)
        self.log_text.setMinimumHeight(180)

        # Log control buttons
        btn_row = QHBoxLayout()
        self.btn_log_start = QPushButton("Start Logging")
        self.btn_log_stop = QPushButton("Stop Logging")
        self.btn_log_stop.setEnabled(False)
        btn_clear = QPushButton("Clear Log")

        self.btn_log_start.clicked.connect(self._on_log_start)
        self.btn_log_stop.clicked.connect(self._on_log_stop)
        btn_clear.clicked.connect(lambda: self.log_text.clear())

        btn_row.addStretch(1)
        btn_row.addWidget(self.btn_log_start)
        btn_row.addWidget(self.btn_log_stop)
        btn_row.addWidget(btn_clear)

        lbox.addWidget(self.log_text)
        lbox.addLayout(btn_row)

        return log_box

    # --- Logging methods ---
    def _desktop_path(self) -> str:
        """Get desktop path."""
        return os.path.expanduser("~/Desktop")

    def _on_log_start(self) -> None:
        """Start logging to file."""
        try:
            ts = datetime.now().strftime("%Y%m%d_%H%M%S")
            name = f"WiFiBLE_Log_{ts}.txt"
            path = os.path.join(self._desktop_path(), name)
            self._log_fp = open(path, "w", encoding="utf-8")
            self._log_path = path
            self._is_logging = True
            self.btn_log_start.setEnabled(False)
            self.btn_log_stop.setEnabled(True)
            self._log(f"[LOG] Start recording -> {path}")
        except Exception as e:
            QMessageBox.critical(self, "Log Error", f"Failed to start logging: {e}")

    def _on_log_stop(self) -> None:
        """Stop logging to file."""
        if self._is_logging:
            try:
                self._log("[LOG] Stop recording.")
                if self._log_fp:
                    self._log_fp.flush()
                    self._log_fp.close()
            except Exception:
                pass
            finally:
                self._is_logging = False
                self._log_fp = None
                self.btn_log_start.setEnabled(True)
                self.btn_log_stop.setEnabled(False)
                if self._log_path:
                    QMessageBox.information(self, "Log saved", f"Saved to:\n{self._log_path}")

    def _log(self, message: str) -> None:
        """Log message to UI and file."""
        # Write to GUI
        self.log_text.appendPlainText(message)
        
        # Write to file if logging enabled
        if self._is_logging and self._log_fp:
            try:
                timestamp = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
                self._log_fp.write(f"[{timestamp}] {message}\n")
                self._log_fp.flush()
            except Exception:
                pass

    # --- BLE methods ---
    def _start_ble_auto(self) -> None:
        """Start BLE worker automatically."""
        if not BLE_AVAILABLE:
            QMessageBox.critical(self, "BLE Missing", "Bleak not available. Please install bleak.")
            return
            
        self.ble_thread = QThread()
        self.ble_worker = BLEWorker()
        self.ble_worker.moveToThread(self.ble_thread)
        
        # Connect signals
        self.ble_thread.started.connect(self.ble_worker.start)
        self.ble_worker.log.connect(self._log)
        self.ble_worker.frame.connect(self._on_ble_frame)
        self.ble_worker.connected.connect(self._on_ble_connected)
        self.ble_worker.disconnected.connect(self._on_ble_disconnected)
        self.ble_worker.rssi.connect(lambda v: self.lbl_rssi.setText(f"RSSI: {v} dBm"))
        
        self.ble_thread.start()

    def _on_ble_connect_clicked(self) -> None:
        """Handle BLE connect button click."""
        if self.ble_worker and not self.ble_worker.is_connected:
            self._log("[BLE] Manual scan requested.")
            self.ble_worker.poke()

    def _on_txp_toggled(self, checked: bool) -> None:
        """Handle TXP control toggle."""
        self.btn_txp.setText("TXP control ON" if checked else "TXP control OFF")
        if self.ble_worker:
            self.ble_worker.set_txp_control_enabled(checked)

    def _on_ble_send_cmd(self) -> None:
        """Send BLE command."""
        txt = self.ble_cmd_edit.text().strip()
        if not txt:
            return
            
        try:
            payload = self._parse_hex_bytes(txt)
        except ValueError as e:
            QMessageBox.critical(self, "Invalid hex", str(e))
            return
            
        if self.ble_worker:
            self.ble_worker.send_raw(payload)
            self._log(f"[GUI] BLE TX: {payload.hex(' ')}")

    def _on_ble_connected(self) -> None:
        """Handle BLE connection."""
        self._log("[BLE] Connected.")
        self.btn_ble_connect.setText("Connected")
        self.btn_ble_connect.setEnabled(False)
        self.btn_txp.setEnabled(True)
        self.btn_txp.setChecked(True)

    def _on_ble_disconnected(self) -> None:
        """Handle BLE disconnection."""
        self._log("[BLE] Disconnected.")
        self.btn_ble_connect.setText("BLE Connect")
        self.btn_ble_connect.setEnabled(True)
        self.btn_txp.blockSignals(True)
        self.btn_txp.setChecked(False)
        self.btn_txp.setText("TXP control OFF")
        self.btn_txp.setEnabled(False)
        self.btn_txp.blockSignals(False)
        self.lbl_rssi.setText("RSSI: — dBm")

    def _on_ble_frame(self, frame_bytes: bytes) -> None:
        """Handle received BLE frame based on configured image format."""
        try:
            # Save raw frame for debugging
            with open(DEBUG_FRAME_FILENAME, "wb") as f:
                f.write(frame_bytes)

            # Display based on configured image format
            if self.image_format == 'JPEG':
                self._display_jpeg_frame(frame_bytes)
            else:  # RGB565
                self._display_rgb565_frame(frame_bytes)

        except Exception as e:
            self._log(f"[BLE][Frame][ERR] {e}")

    def _display_jpeg_frame(self, jpeg_bytes: bytes) -> None:
        """Display JPEG frame directly."""
        try:
            # Load JPEG from bytes
            image = Image.open(BytesIO(jpeg_bytes))
            
            # Convert to RGB if necessary (handle RGBA, grayscale, etc.)
            if image.mode != 'RGB':
                image = image.convert('RGB')
            
            # Save for potential debugging/reuse
            image.save("img.jpg", "JPEG")
            
            # Convert PIL Image to QPixmap
            import io
            with io.BytesIO() as output:
                image.save(output, format="PPM")
                data = output.getvalue()
            
            pm = QPixmap()
            pm.loadFromData(data, "PPM")
            
            if not pm.isNull():
                self.video_label.setPixmap(pm)
                self._log(f"[BLE][JPEG] Displayed {len(jpeg_bytes)} bytes ({image.width}x{image.height})")
            else:
                self._log(f"[BLE][JPEG][ERR] Failed to load JPEG pixmap")
                
        except Exception as e:
            self._log(f"[BLE][JPEG][ERR] {e}")

    def _display_rgb565_frame(self, rgb565_bytes: bytes) -> None:
        """Display RGB565 frame directly without JPEG conversion."""
        try:
            # Validate RGB565 data size
            if not ImageProcessor.is_valid_rgb565_size(rgb565_bytes):
                self._log(f"[BLE][RGB565][ERR] Invalid RGB565 size: {len(rgb565_bytes)} bytes")
                return

            # Convert RGB565 to RGB888
            rgb888_array = ImageProcessor.rgb565_to_rgb888(rgb565_bytes)

            # Create QImage from numpy array
            height, width, channel = rgb888_array.shape
            bytes_per_line = 3 * width
            qimage = QImage(rgb888_array.data, width, height, bytes_per_line, QImage.Format_RGB888)

            # Convert to QPixmap and display
            pm = QPixmap.fromImage(qimage)
            if not pm.isNull():
                self.video_label.setPixmap(pm)
                self._log(f"[BLE][RGB565] Displayed {len(rgb565_bytes)} bytes ({width}x{height})")
            else:
                self._log(f"[BLE][RGB565][ERR] Failed to create QPixmap from QImage")

        except Exception as e:
            self._log(f"[BLE][RGB565][ERR] {e}")

    def _on_send_bbox_clicked(self) -> None:
        """Send bounding box coordinates."""
        try:
            x = float(self.edit_bbox_x.text().strip())
            y = float(self.edit_bbox_y.text().strip())
        except Exception:
            QMessageBox.critical(self, "BBox Error", "Please enter valid floating point numbers (X and Y).")
            return

        if not self.ble_worker or not self.ble_worker.is_connected:
            QMessageBox.critical(self, "BLE not connected", "Please connect BLE first before sending BBox.")
            return

        self.ble_worker.send_bbox(x, y)
        self._log(f"[GUI] Request send BBox: ({x:.2f}, {y:.2f})")

    # --- WiFi methods ---
    def _on_wifi_connect_clicked(self) -> None:
        """Handle WiFi connect button click."""
        ip, port = self.target_server
        
        try:
            if self.client is not None:
                self.client.stop_signal.emit()
                self.client.stop()
                self.socket_thread.quit()
                self.socket_thread.wait()
        except Exception:
            pass

        self.socket_thread = QThread()
        
        # Create appropriate client based on configured protocol
        if self.wifi_protocol == 'TCP':
            self.client = TcpClient(ip, port, local_port=60000)
            protocol_msg = "TCP"
            # Connect error signal for TCP client
            if hasattr(self.client, 'connection_error'):
                self.client.connection_error.connect(self._on_tcp_connection_error)
        else:
            self.client = SocketClient(ip, port, local_port=60000)
            protocol_msg = "UDP"
        
        self.client.moveToThread(self.socket_thread)
        
        self.socket_thread.started.connect(self.client.run)
        self.client.command_receiving_signal.connect(self._on_udp_frame)
        
        self.socket_thread.start()
        
        if self.wifi_protocol == 'TCP':
            self._log(f"[Wi-Fi] Connecting TCP to {ip}:{port}")
        else:
            self._log(f"[Wi-Fi] Listening UDP at 0.0.0.0:60000; target={ip}:{port}")
        
        try:
            self.client.send_command("55 0F AA")
        except Exception:
            pass

    def _on_tcp_connection_error(self, error_msg: str) -> None:
        """Handle TCP connection errors."""
        self._log(f"[Wi-Fi][TCP][ERR] {error_msg}")

    def _on_wifi_disconnect_clicked(self) -> None:
        """Handle WiFi disconnect button click."""
        try:
            if self.client:
                self.client.command_receiving_signal.disconnect(self._on_udp_frame)
        except Exception:
            pass
            
        try:
            if self.client:
                self.client.stop_signal.emit()
                self.client.stop()
            if self.socket_thread:
                self.socket_thread.quit()
                self.socket_thread.wait()
        except Exception:
            pass
            
        self.client = None
        self.socket_thread = None
        self._log("[Wi-Fi] Disconnected.")

    def _on_udp_frame(self, full_frame: bytes) -> None:
        """Handle received UDP frame."""
        msg = self.camera.process_command(full_frame)
        self._log(msg)
        
        if msg.startswith("FrameSize"):
            if os.path.exists("img.jpg"):
                self.video_label.setPixmap(QPixmap("img.jpg"))

    def _update_target_server(self, text: str) -> None:
        """Update target server from UI input."""
        if ':' in text:
            ip, port = text.split(':', 1)
            try:
                self.target_server = (ip.strip(), int(port.strip()))
            except Exception:
                pass

    # ========== Video Display Methods ==========
    def set_video_aspect_ratio(self, ratio: float) -> None:
        """
        Set the video display aspect ratio.
        
        Args:
            ratio: Aspect ratio as width/height
                  Examples: 16/9=1.78, 4/3=1.33, 1=square
        """
        self.video_label.set_fixed_aspect_ratio(ratio)
        self._log(f"Video aspect ratio set to {ratio:.2f} ({ratio}:1)")

    def set_video_aspect_ratio_preset(self, preset: str) -> None:
        """
        Set video aspect ratio using common presets.
        
        Args:
            preset: Preset name ('16:9', '4:3', 'square', 'rgb565')
        """
        presets = {
            '16:9': 16/9,      # 1.78 - Widescreen
            '4:3': 4/3,        # 1.33 - Standard/TV
            'square': 1.0,     # 1.0 - Square
            'rgb565': 320/240, # 1.33 - Current camera format
        }
        
        if preset in presets:
            self.set_video_aspect_ratio(presets[preset])
        else:
            self._log(f"Unknown aspect ratio preset: {preset}")
            self._log(f"Available presets: {', '.join(presets.keys())}")

    # ========== Utility Methods ==========
    @staticmethod
    def _parse_hex_bytes(s: str) -> bytes:
        """Parse hex string to bytes."""
        tokens = (
            s.replace(",", " ")
             .replace("\n", " ")
             .replace("\t", " ")
             .split()
        )
        if not tokens:
            raise ValueError("Empty command.")
            
        out = bytearray()
        for tok in tokens:
            t = tok.lower()
            if t.startswith("0x"):
                t = t[2:]
            if not t:
                raise ValueError(f"Bad token: '{tok}'")
            try:
                v = int(t, 16)
            except Exception:
                raise ValueError(f"Bad hex token: '{tok}'")
            if not (0 <= v <= 255):
                raise ValueError(f"Byte out of range (0-255): '{tok}'")
            out.append(v)
        return bytes(out)

    def closeEvent(self, event) -> None:
        """Handle application close event."""
        # Stop file logging
        try:
            if self._is_logging:
                self._on_log_stop()
        except Exception:
            pass
            
        # Stop UDP
        try:
            if self.client:
                self.client.stop_signal.emit()
                self.client.stop()
            if self.socket_thread:
                self.socket_thread.quit()
                self.socket_thread.wait()
        except Exception:
            pass
            
        # Stop BLE
        try:
            if self.ble_worker:
                self.ble_worker.stop()
            if self.ble_thread:
                self.ble_thread.quit()
                self.ble_thread.wait()
        except Exception:
            pass
            
        event.accept()


def main():
    """Main application entry point."""
    app = QApplication(sys.argv)
    
    # Set more compact global font/spacing (adjustable as needed)
    font = app.font()
    font.setPointSize(font.pointSize() - 1)
    app.setFont(font)

    window = WifiCamHostGUI()
    window.show()
    
    sys.exit(app.exec())


if __name__ == "__main__":
    main()