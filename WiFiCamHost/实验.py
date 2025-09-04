#!/usr/bin/env python3
# -*- coding: utf-8 -*-

import sys
import time
import asyncio
import socket
from io import BytesIO
from typing import Optional

from PIL import Image
from PyQt5.QtCore import *
from PyQt5.QtGui import *
from PyQt5.QtWidgets import *

# =============== BLE ===============
try:
    from bleak import BleakScanner, BleakClient
    BLE_AVAILABLE = True
except Exception:
    BLE_AVAILABLE = False

SERVICE_UUID        = "6e400001-b5a3-f393-e0a9-e50e24dcca3e"
RX_CHAR_UUID        = "6e400002-b5a3-f393-e0a9-e50e24dcca3e"  # 写入控制
TX_CHAR_UUID        = "6e400003-b5a3-f393-e0a9-e50e24dcca3e"  # 图像分片通知
IMG_INFO_CHAR_UUID  = "6e400004-b5a3-f393-e0a9-e50e24dcca3e"  # 帧长度信息（可选）

# =============== 图像处理（保持简单） ===============
class ArducamMegaCameraDataProcess:
    def __init__(self):
        self._bytes_accum = 0
        self._frames_accum = 0
        self._t_start = time.time()

    def on_frame(self, jpeg_bytes: bytes) -> str:
        # 保存并回显
        try:
            img = Image.open(BytesIO(jpeg_bytes))
            img.save("img.jpg", "JPEG")
            size = len(jpeg_bytes)
        except Exception:
            size = len(jpeg_bytes)

        # 统计
        self._bytes_accum += size
        self._frames_accum += 1
        now = time.time()
        elapsed = now - self._t_start
        msg = f"FrameSize: {size} Bytes"
        if elapsed >= 1.0:
            fps = self._frames_accum / elapsed
            kbps = (self._bytes_accum * 8) / 1024.0 / elapsed
            msg += f" | FPS: {fps:.2f} | Throughput: {kbps:.2f} kbps"
            self._t_start = now
            self._bytes_accum = 0
            self._frames_accum = 0
        return msg

# =============== 4:3 等比显示的 QLabel ===============
class AspectRatioLabel(QLabel):
    """始终按 KeepAspectRatio 渲染当前帧，不拉伸；固定 1600×1200。"""
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.setAlignment(Qt.AlignCenter)
        self.setStyleSheet("background:#444; color:#ddd;")
        self.setFixedSize(1600, 1200)     # 与“原来的保持一致”：固定 1600x1200
        self._orig_pixmap: Optional[QPixmap] = None

    def setPixmapKeepRatio(self, pm: QPixmap):
        self._orig_pixmap = pm
        if pm.isNull():
            super().setPixmap(pm)
            return
        scaled = pm.scaled(self.size(), Qt.KeepAspectRatio, Qt.SmoothTransformation)
        super().setPixmap(scaled)

    def resizeEvent(self, e):
        super().resizeEvent(e)
        if self._orig_pixmap and not self._orig_pixmap.isNull():
            scaled = self._orig_pixmap.scaled(self.size(), Qt.KeepAspectRatio, Qt.SmoothTransformation)
            super().setPixmap(scaled)

# =============== Wi-Fi 流接收（UDP/TCP，Auto/MJPEG/Framed） ===============
class WiFiStreamWorker(QObject):
    log = pyqtSignal(str)
    frame = pyqtSignal(bytes)
    connected = pyqtSignal()
    disconnected = pyqtSignal()

    def __init__(self, parent=None):
        super().__init__(parent)
        self._thread_running = False
        self._sock: Optional[socket.socket] = None
        self._mode = "UDP"      # "UDP" or "TCP"
        self._ip = ""
        self._port = 0
        self._buf = bytearray()
        self._format = "AUTO"   # "AUTO" / "MJPEG" / "FRAMED"

    @pyqtSlot(str, int, str, str)
    def start_connect(self, ip: str, port: int, mode: str, fmt: str):
        """mode: 'UDP' 本地监听; 'TCP' 主动连接相机
           fmt: 'AUTO' / 'MJPEG' / 'FRAMED'"""
        if self._thread_running:
            self.log.emit("[Wi-Fi] 已在运行。")
            return
        self._mode = mode.upper().strip()
        self._ip = ip.strip()
        self._port = int(port)
        self._format = (fmt or "AUTO").upper().strip()
        self._thread_running = True
        QTimer.singleShot(0, self._run)

    @pyqtSlot()
    def stop(self):
        self._thread_running = False
        try:
            if self._sock:
                self._sock.close()
        except Exception:
            pass
        self._sock = None

    def _emit_disconnect(self, reason=""):
        if reason:
            self.log.emit(f"[Wi-Fi] 断开：{reason}")
        else:
            self.log.emit("[Wi-Fi] 断开。")
        self.disconnected.emit()

    def _run(self):
        try:
            if self._mode == "UDP":
                self._sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                self._sock.settimeout(0.2)
                self._sock.bind(("0.0.0.0", self._port))
                self.log.emit(f"[Wi-Fi][UDP] 本地监听 0.0.0.0:{self._port}")
                # 如果填写了相机 IP，则先发一个 “HELLO” 让对端知道回哪个端口
                if self._ip:
                    try:
                        self._sock.sendto(b"HELLO", (self._ip, self._port))
                        self.log.emit(f"[Wi-Fi][UDP] 已向 {self._ip}:{self._port} 发送 HELLO。")
                    except Exception as e:
                        self.log.emit(f"[Wi-Fi][UDP][WARN] HELLO 发送失败：{e}")
                self.connected.emit()
                while self._thread_running:
                    try:
                        data, _ = self._sock.recvfrom(65535)
                    except socket.timeout:
                        continue
                    except Exception as e:
                        self._emit_disconnect(str(e))
                        break
                    self._buf.extend(data)
                    self._process_buffer()
            else:
                # TCP 主动连接
                if not self._ip:
                    self._emit_disconnect("TCP 模式需要填写相机 IP。")
                    return
                self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                self._sock.settimeout(5.0)
                self.log.emit(f"[Wi-Fi][TCP] 连接 {self._ip}:{self._port} ...")
                self._sock.connect((self._ip, self._port))
                self._sock.settimeout(0.5)
                self.log.emit("[Wi-Fi][TCP] 已连接。")
                self.connected.emit()
                while self._thread_running:
                    try:
                        chunk = self._sock.recv(65536)
                        if not chunk:
                            self._emit_disconnect("对端关闭。")
                            break
                    except socket.timeout:
                        continue
                    except Exception as e:
                        self._emit_disconnect(str(e))
                        break
                    self._buf.extend(chunk)
                    self._process_buffer()
        finally:
            self.stop()

    # --------- 解析调度：支持 AUTO / MJPEG / FRAMED ---------
    def _process_buffer(self):
        made = True
        while made:
            made = False
            # 优先处理“帧化”格式（避免把 header 中的 FF D9 误判为 EOI）
            if self._format in ("AUTO", "FRAMED"):
                if self._try_extract_framed():
                    made = True
                    continue
            if self._format in ("AUTO", "MJPEG"):
                if self._try_extract_mjpeg():
                    made = True

    # --------- 帧化格式：FF AA | type | len[3:7] | payload | FF BB ---------
    def _try_extract_framed(self) -> bool:
        s = self._buf.find(b"\xFF\xAA")
        if s == -1:
            return False
        if s > 0:
            del self._buf[:s]

        if len(self._buf) < 7:
            return False
        frame_type = self._buf[2]
        payload_len = int.from_bytes(self._buf[3:7], "little", signed=False)
        total = 7 + payload_len + 2
        if payload_len < 0 or payload_len > 10_000_000:
            del self._buf[:2]   # 异常长度，跳过起始标志
            return True
        if len(self._buf) < total:
            return False
        if self._buf[total-2:total] != b"\xFF\xBB":
            del self._buf[0:2]  # 尾标错，滑动窗口
            return True

        payload = bytes(self._buf[7:7+payload_len])
        if frame_type == 0x01:
            self.frame.emit(payload)
        else:
            self.log.emit(f"[Wi-Fi][FRAMED] 非图像 type=0x{frame_type:02X}, {payload_len}B（已忽略）")

        del self._buf[:total]
        return True

    # --------- 纯 MJPEG（按 SOI/EOI 提取） ---------
    def _try_extract_mjpeg(self) -> bool:
        j = self._buf.find(b"\xFF\xD9")  # EOI
        if j == -1:
            return False
        s = self._buf.rfind(b"\xFF\xD8", 0, j+2)  # SOI
        if s == -1:
            s = 0
        frame = bytes(self._buf[s:j+2])
        self.frame.emit(frame)
        del self._buf[:j+2]
        return True

# =============== BLE Worker（自动重连） ===============
class BLEWorker(QObject):
    log = pyqtSignal(str)
    frame = pyqtSignal(bytes)       # 完整 JPEG 帧
    connected = pyqtSignal()
    disconnected = pyqtSignal()

    def __init__(self, parent=None):
        super().__init__(parent)
        self._loop = None
        self._task = None
        self._stop_evt = None
        self._client: Optional[BleakClient] = None

        # 组帧状态
        self._frame_expected = 0
        self._frame_buf = bytearray()
        self._write_pos = 0
        self._last_frame_ts = 0.0

    @pyqtSlot()
    def start(self):
        self._loop = asyncio.new_event_loop()
        asyncio.set_event_loop(self._loop)
        self._stop_evt = asyncio.Event()
        self._task = self._loop.create_task(self._main())
        try:
            self._loop.run_until_complete(self._task)
        except asyncio.CancelledError:
            pass
        except Exception as e:
            self.log.emit(f"[BLE] Fatal: {e}")
        finally:
            try:
                if self._client and self._client.is_connected:
                    self._loop.run_until_complete(self._client.disconnect())
            except Exception:
                pass
            try:
                self._loop.stop()
                self._loop.close()
            except Exception:
                pass
            self.disconnected.emit()

    @pyqtSlot()
    def stop(self):
        if self._loop and not self._loop.is_closed():
            self._loop.call_soon_threadsafe(self._stop_evt.set)

    @pyqtSlot(bytes)
    def send_raw(self, payload: bytes):
        # 在线程安全上下文中调度 BLE 写
        if self._loop and self._client and self._client.is_connected:
            async def _send():
                try:
                    await self._client.write_gatt_char(RX_CHAR_UUID, payload, response=True)
                    self.log.emit(f"[BLE][TX] {payload.hex(' ')}")
                except Exception as e:
                    self.log.emit(f"[BLE][TX][ERR] {e}")
            self._loop.call_soon_threadsafe(lambda: asyncio.create_task(_send()))
        else:
            self.log.emit("[BLE][TX][ERR] Not connected.")

    async def _main(self):
        """自动扫描 + 自动重连循环，直到 stop_evt 设置。"""
        backoff = 1.0
        while not self._stop_evt.is_set():
            try:
                self.log.emit("[BLE] Scanning by service UUID...")
                addr = await self._find_addr(timeout=8.0)
                if not addr:
                    self.log.emit("[BLE] 未找到目标设备，重试中...")
                    await asyncio.sleep(backoff)
                    backoff = min(backoff * 1.5, 5.0)
                    continue
                backoff = 1.0

                client = BleakClient(addr)
                try:
                    await client.connect()
                    if not client.is_connected:
                        self.log.emit("[BLE][ERR] Connect failed.")
                        await asyncio.sleep(1.0)
                        continue

                    self._client = client
                    self.connected.emit()
                    self.log.emit(f"[BLE] Connected: {addr}")

                    # 订阅通知
                    try:
                        await client.start_notify(IMG_INFO_CHAR_UUID, self._img_info_handler)
                    except Exception as e:
                        self.log.emit(f"[BLE] start_notify IMG_INFO failed: {e}")
                    try:
                        await client.start_notify(TX_CHAR_UUID, self._tx_handler)
                    except Exception as e:
                        self.log.emit(f"[BLE] start_notify TX failed: {e}")

                    while not self._stop_evt.is_set() and client.is_connected:
                        await asyncio.sleep(0.2)

                except Exception as e:
                    self.log.emit(f"[BLE][ERR] {e}")
                finally:
                    try:
                        if client.is_connected:
                            try:
                                await client.stop_notify(TX_CHAR_UUID)
                            except Exception:
                                pass
                            try:
                                await client.stop_notify(IMG_INFO_CHAR_UUID)
                            except Exception:
                                pass
                            await client.disconnect()
                    except Exception:
                        pass

                    self.disconnected.emit()
                    self.log.emit("[BLE] Disconnected. Will retry...")

                    # 重置组帧状态
                    self._frame_expected = 0
                    self._frame_buf = bytearray()
                    self._write_pos = 0
                    self._client = None

                    await asyncio.sleep(backoff)
                    backoff = min(backoff * 1.5, 5.0)

            except Exception as e:
                self.log.emit(f"[BLE][Loop][ERR] {e}")
                await asyncio.sleep(1.0)

    async def _find_addr(self, timeout: float = 8.0) -> Optional[str]:
        def _filter(d, ad):
            uuids = (ad.service_uuids or [])
            return any((u or "").lower() == SERVICE_UUID.lower() for u in uuids)
        dev = await BleakScanner.find_device_by_filter(_filter, timeout=timeout)
        return dev.address if dev else None

    # ============ 组帧 ============
    def _parse_img_info_length(self, payload: bytes) -> int:
        if len(payload) >= 5:
            n = int.from_bytes(payload[1:5], "little")
            if 64 <= n <= 2_000_000:
                return n
        if len(payload) >= 4:
            n = int.from_bytes(payload[0:4], "little")
            if 64 <= n <= 2_000_000:
                return n
        return 0

    def _img_info_handler(self, _sender, data: bytearray):
        size = self._parse_img_info_length(bytes(data))
        self._frame_expected = size
        self._write_pos = 0
        self._last_frame_ts = time.monotonic()
        if size > 0:
            self._frame_buf = bytearray(size)
            self.log.emit(f"[BLE] IMG_INFO: expect {size} bytes")
        else:
            self._frame_buf = bytearray()

    def _complete_frame(self, buf: bytes):
        self.frame.emit(buf)
        self._frame_expected = 0
        self._frame_buf = bytearray()
        self._write_pos = 0

    def _tx_handler(self, _sender, data: bytearray):
        chunk = bytes(data)

        # IMG_INFO 模式
        if self._frame_expected > 0:
            view = memoryview(chunk)
            while len(view):
                remain = self._frame_expected - self._write_pos
                n = min(remain, len(view))
                if n > 0:
                    self._frame_buf[self._write_pos:self._write_pos+n] = view[:n]
                    self._write_pos += n
                    view = view[n:]
                if self._write_pos >= self._frame_expected:
                    self._complete_frame(bytes(self._frame_buf[:self._write_pos]))
                    if len(view):
                        # 余量当作无长度模式残片
                        self._frame_buf = bytearray()
                        self._frame_buf.extend(view)
                        self._scan_and_split_eoi()
                        break
        else:
            # 无长度模式：找 EOI FF D9
            self._frame_buf.extend(chunk)
            self._scan_and_split_eoi()

    def _scan_and_split_eoi(self):
        i = 0
        while True:
            j = self._frame_buf.find(b"\xFF\xD9")
            if j == -1:
                break
            frame_bytes = bytes(self._frame_buf[:j+2])
            self._complete_frame(frame_bytes)
            self._frame_buf = self._frame_buf[j+2:]
            i = 0

# =============== GUI ===============
class WifiCamHostGUI(QMainWindow):
    # 用信号把 GUI 参数安全地发到跨线程的 worker（避免 PyQt 没有 Q_ARG 的问题）
    sig_wifi_connect = pyqtSignal(str, int, str, str)
    sig_wifi_disconnect = pyqtSignal()

    def __init__(self):
        super().__init__()
        self.resize(1200, 900)
        self.setWindowTitle("BLE/Wi-Fi Camera Host")
        self.setWindowIcon(QIcon("icon.png"))

        if not BLE_AVAILABLE:
            QMessageBox.critical(self, "Error", "Bleak not available. Please install bleak.")
            sys.exit(1)

        self.camera = ArducamMegaCameraDataProcess()

        # BLE 线程
        self.ble_thread = QThread()
        self.ble_worker = BLEWorker()
        self.ble_worker.moveToThread(self.ble_thread)
        self.ble_thread.started.connect(self.ble_worker.start)
        self.ble_worker.log.connect(self._append_log)
        self.ble_worker.frame.connect(self._on_ble_frame)
        self.ble_worker.connected.connect(lambda: self._append_log("[BLE] Connected."))
        self.ble_worker.disconnected.connect(lambda: self._append_log("[BLE] Disconnected."))

        # Wi-Fi 线程
        self.wifi_thread = QThread()
        self.wifi_worker = WiFiStreamWorker()
        self.wifi_worker.moveToThread(self.wifi_thread)
        self.wifi_worker.log.connect(self._append_log)
        self.wifi_worker.frame.connect(self._on_wifi_frame)
        self.wifi_worker.connected.connect(lambda: self._append_log("[Wi-Fi] Connected."))
        self.wifi_worker.disconnected.connect(lambda: self._append_log("[Wi-Fi] Disconnected."))

        # 连接 GUI 信号到 worker 槽（QueuedConnection）
        self.sig_wifi_connect.connect(self.wifi_worker.start_connect, Qt.QueuedConnection)
        self.sig_wifi_disconnect.connect(self.wifi_worker.stop, Qt.QueuedConnection)

        self.create_layout()

        # 程序启动即连接 BLE（自动重连）
        self.ble_thread.start()

    def create_layout(self):
        main = QWidget()
        layout = QVBoxLayout(main)
        splitter = QSplitter(Qt.Horizontal)
        layout.addWidget(splitter)

        # 左：视频显示（固定 1600×1200）
        left = QWidget()
        left_lyt = QVBoxLayout(left)
        self.video_label = AspectRatioLabel("Video/Image will show here!")
        left_lyt.addWidget(self.video_label, alignment=Qt.AlignCenter)
        splitter.addWidget(left)

        # 右：日志 + 命令 + Wi-Fi
        right = QWidget()
        rlyt = QVBoxLayout(right)

        # 日志
        log_group = QGroupBox("Log")
        log_lyt = QVBoxLayout(log_group)
        self.log_text = QTextEdit()
        self.log_text.setReadOnly(True)
        self.log_text.setPlaceholderText("BLE/Wi-Fi logs will appear here.")
        log_lyt.addWidget(self.log_text)
        rlyt.addWidget(log_group)

        # 命令输入（BLE）
        cmd_group = QGroupBox("Send Command (BLE -> RX_CHAR)")
        cmd_lyt = QVBoxLayout(cmd_group)

        tip = QLabel("输入十六进制字节，空格分隔，例如：\n"
                     "  0x08 0x01   （使能 Wi-Fi 传输）\n"
                     "  0x02 0x01   （使能 BLE 传输）\n"
                     "按 Enter 或点击 Send 发送。")
        tip.setWordWrap(True)
        cmd_lyt.addWidget(tip)

        row = QHBoxLayout()
        self.cmd_edit = QLineEdit()
        self.cmd_edit.setPlaceholderText("e.g. 0x08 0x01")
        self.cmd_edit.returnPressed.connect(self._on_send_clicked)
        row.addWidget(self.cmd_edit)

        send_btn = QPushButton("Send")
        send_btn.clicked.connect(self._on_send_clicked)
        row.addWidget(send_btn)
        cmd_lyt.addLayout(row)

        rlyt.addWidget(cmd_group)

        # === Wi-Fi 地址 + Connect 区 ===
        wifi_group = QGroupBox("Wi-Fi 图像接收")
        wlyt = QGridLayout(wifi_group)

        self.wifi_mode = QComboBox()
        self.wifi_mode.addItems(["UDP (本地监听)", "TCP (主动连接)"])

        self.wifi_format = QComboBox()
        self.wifi_format.addItems(["Auto", "MJPEG (EOI)", "Framed (FFAA/len/FFBB)"])

        self.wifi_ip_edit = QLineEdit()
        self.wifi_ip_edit.setPlaceholderText("Wi-Fi 地址（TCP 模式需填相机 IP；UDP 可留空）")

        self.wifi_port = QSpinBox()
        self.wifi_port.setRange(1, 65535)
        self.wifi_port.setValue(5000)

        self.wifi_connect_btn = QPushButton("Wi-Fi Connect")
        self.wifi_disconnect_btn = QPushButton("Wi-Fi Disconnect")

        self.wifi_connect_btn.clicked.connect(self._on_wifi_connect_clicked)
        self.wifi_disconnect_btn.clicked.connect(self._on_wifi_disconnect_clicked)

        # 布局：5列
        # row0: 模式 | combobox | 格式 | combobox | （空）
        wlyt.addWidget(QLabel("模式："), 0, 0)
        wlyt.addWidget(self.wifi_mode, 0, 1)
        wlyt.addWidget(QLabel("格式："), 0, 2)
        wlyt.addWidget(self.wifi_format, 0, 3, 1, 2)

        # row1: IP 标签 | IP 输入(跨2列) | 端口标签 | 端口
        wlyt.addWidget(QLabel("Wi-Fi 地址(IP)："), 1, 0)
        wlyt.addWidget(self.wifi_ip_edit, 1, 1, 1, 2)
        wlyt.addWidget(QLabel("端口："), 1, 3)
        wlyt.addWidget(self.wifi_port, 1, 4)

        # row2: 占位
        wlyt.addWidget(self.wifi_connect_btn, 2, 3)
        wlyt.addWidget(self.wifi_disconnect_btn, 2, 4)

        rlyt.addWidget(wifi_group)

        # 清空日志按钮
        clear_btn = QPushButton("Clear Log")
        clear_btn.clicked.connect(lambda: self.log_text.clear())
        rlyt.addWidget(clear_btn)

        rlyt.addStretch(1)
        splitter.addWidget(right)
        self.setCentralWidget(main)

    # =============== 事件处理 ===============
    def _append_log(self, text: str):
        self.log_text.append(text)

    def _display_jpeg(self, jpeg_bytes: bytes):
        try:
            with open("img.jpg", "wb") as f:
                f.write(jpeg_bytes)
            pm = QPixmap("img.jpg")
            if not pm.isNull():
                self.video_label.setPixmapKeepRatio(pm)
        except Exception as e:
            self._append_log(f"[Display][ERR] {e}")

    def _on_ble_frame(self, jpeg_bytes: bytes):
        try:
            msg = self.camera.on_frame(jpeg_bytes)
            self._append_log("[BLE] " + msg)
            self._display_jpeg(jpeg_bytes)
        except Exception as e:
            self._append_log(f"[BLE][Frame][ERR] {e}")

    def _on_wifi_frame(self, jpeg_bytes: bytes):
        try:
            msg = self.camera.on_frame(jpeg_bytes)
            self._append_log("[Wi-Fi] " + msg)
            self._display_jpeg(jpeg_bytes)
        except Exception as e:
            self._append_log(f"[Wi-Fi][Frame][ERR] {e}")

    def _on_send_clicked(self):
        text = self.cmd_edit.text().strip()
        if not text:
            return
        try:
            payload = self._parse_hex_bytes(text)
        except ValueError as e:
            QMessageBox.critical(self, "Invalid hex", str(e))
            return
        self.ble_worker.send_raw(payload)
        self._append_log(f"[GUI] Sent: {payload.hex(' ')}")

    def _on_wifi_connect_clicked(self):
        mode_text = self.wifi_mode.currentText()
        mode = "UDP" if "UDP" in mode_text else "TCP"
        ip = self.wifi_ip_edit.text().strip()
        port = int(self.wifi_port.value())

        fmt_text = self.wifi_format.currentText()
        if "MJPEG" in fmt_text:
            fmt = "MJPEG"
        elif "Framed" in fmt_text or "FFAA" in fmt_text:
            fmt = "FRAMED"
        else:
            fmt = "AUTO"

        if not self.wifi_thread.isRunning():
            self.wifi_thread.start()

        # 通过信号把参数发给 worker（线程安全）
        self.sig_wifi_connect.emit(ip, port, mode, fmt)
        self._append_log(f"[Wi-Fi] 尝试 {mode} 模式, 格式={fmt}, IP={ip or 'N/A'}, Port={port}")

    def _on_wifi_disconnect_clicked(self):
        self.sig_wifi_disconnect.emit()

    @staticmethod
    def _parse_hex_bytes(s: str) -> bytes:
        """
        支持格式：
          "0x08 0x01" / "08 01" / "8 1" / "08,01"
        """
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
                val = int(t, 16)
            except Exception:
                raise ValueError(f"Bad hex token: '{tok}'")
            if not (0 <= val <= 255):
                raise ValueError(f"Byte out of range (0-255): '{tok}'")
            out.append(val)
        return bytes(out)

    # =============== 关闭清理 ===============
    def closeEvent(self, event):
        try:
            if self.ble_worker:
                self.ble_worker.stop()
            if self.ble_thread:
                self.ble_thread.quit()
                self.ble_thread.wait()

            if self.wifi_worker:
                self.wifi_worker.stop()
            if self.wifi_thread:
                self.wifi_thread.quit()
                self.wifi_thread.wait()
        except Exception:
            pass
        event.accept()

# =============== main ===============
if __name__ == "__main__":
    app = QApplication(sys.argv)
    w = WifiCamHostGUI()
    w.show()
    sys.exit(app.exec())
