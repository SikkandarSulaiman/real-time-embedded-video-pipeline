#!/usr/bin/env python3
"""
BLE communication module for WiFi-BLE Video Transfer application.
Handles BLE connection, frame assembly, and throughput control.
"""

import asyncio
import math
import struct
import time
from typing import Optional

from PyQt5.QtCore import QObject, pyqtSignal, pyqtSlot

from ..config import (
    SERVICE_UUID, RX_CHAR_UUID, TX_CHAR_UUID, IMG_INFO_CHAR_UUID,
    STRICT_MODE, TXP_MIN, TXP_MAX, TXP_DEFAULT, RATE_TARGET_BPS,
    EWMA_TAU_SEC, PRINT_EVERY_SEC
)
from ..core.pid_controller import SimplePID
from ..core.image_processing import ImageProcessor

# Try to import BLE libraries with graceful fallback
try:
    from bleak import BleakScanner, BleakClient
    BLE_AVAILABLE = True
except ImportError:
    BLE_AVAILABLE = False
    BleakScanner = None
    BleakClient = None


class BLEWorker(QObject):
    """
    BLE communication worker with strict frame assembly and throughput control.
    
    Features:
    - Automatic device discovery and connection
    - Frame assembly with length validation
    - Throughput monitoring and TXP control
    - RSSI monitoring
    - Robust error handling and reconnection
    """
    
    # Signals
    log = pyqtSignal(str)
    frame = pyqtSignal(bytes)        # Complete RGB565 frame
    connected = pyqtSignal()
    disconnected = pyqtSignal()
    rssi = pyqtSignal(int)           # RSSI signal

    @property
    def is_connected(self) -> bool:
        """Check if BLE client is connected."""
        return bool(self._client and self._client.is_connected)

    def __init__(self):
        """Initialize BLE worker."""
        super().__init__()
        
        if not BLE_AVAILABLE:
            self.log.emit("[BLE][ERR] Bleak library not available")
            return
            
        self._loop: Optional[asyncio.AbstractEventLoop] = None
        self._task: Optional[asyncio.Task] = None
        self._stop_evt: Optional[asyncio.Event] = None
        self._poke_evt: Optional[asyncio.Event] = None
        self._client: Optional[BleakClient] = None

        # Frame assembly
        self._frame_expected = 0
        self._frame_buf = bytearray()
        self._write_pos = 0

        # Throughput statistics
        self._bytes_in_window = 0
        self._frames_in_window = 0
        self._win_t0 = 0.0
        self._print_every = PRINT_EVERY_SEC
        self._last_rate_bps = 0.0

        # TXP control
        self._ewma_rate_bps: Optional[float] = None
        self._ewma_tau_sec = EWMA_TAU_SEC
        self._txp_enabled = False
        self._txp_value = TXP_DEFAULT
        self._txp_min = TXP_MIN
        self._txp_max = TXP_MAX
        self._rate_target_bps = RATE_TARGET_BPS
        self._pid = SimplePID()

        # RSSI monitoring
        self._last_rssi: Optional[int] = None
        self._rssi_warned = False

    # --- GUI interface methods ---
    @pyqtSlot(bool)
    def set_txp_control_enabled(self, enabled: bool) -> None:
        """Enable/disable transmission power control."""
        if self._loop and not self._loop.is_closed():
            def _do():
                self._txp_enabled = enabled
                if enabled:
                    self._pid.reset()
                    target_kbps = self._rate_target_bps / 1000
                    self.log.emit(f"[BLE][TXP] control enabled, target = {target_kbps:.0f} kbps")
                else:
                    self.log.emit("[BLE][TXP] control disabled")
            self._loop.call_soon_threadsafe(_do)

    @pyqtSlot()
    def start(self) -> None:
        """Start BLE worker in new event loop."""
        if not BLE_AVAILABLE:
            self.log.emit("[BLE][ERR] Cannot start - Bleak not available")
            return
            
        self._loop = asyncio.new_event_loop()
        asyncio.set_event_loop(self._loop)
        self._stop_evt = asyncio.Event()
        self._poke_evt = asyncio.Event()
        self._task = self._loop.create_task(self._main())
        
        try:
            self._loop.run_until_complete(self._task)
        except asyncio.CancelledError:
            pass
        except Exception as e:
            self.log.emit(f"[BLE] Fatal: {e}")
        finally:
            self._cleanup()

    @pyqtSlot()
    def stop(self) -> None:
        """Stop BLE worker."""
        if self._loop and not self._loop.is_closed():
            self._loop.call_soon_threadsafe(self._stop_evt.set)

    @pyqtSlot()
    def poke(self) -> None:
        """Wake up worker for immediate action."""
        if self._loop and self._poke_evt and not self._loop.is_closed():
            self._loop.call_soon_threadsafe(self._poke_evt.set)

    @pyqtSlot(bytes)
    def send_raw(self, payload: bytes) -> None:
        """Send raw data to BLE device."""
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

    @pyqtSlot(float, float)
    def send_bbox(self, x: float, y: float) -> None:
        """Send bounding box coordinates to Nordic device: 0x0B + <ff, LE>"""
        if not (self._loop and self._client and self._client.is_connected):
            self.log.emit("[BLE][ITS][BORDER][ERR] Not connected.")
            return

        async def _send():
            try:
                payload = struct.pack('<ff', float(x), float(y))
                full_payload = bytes([0x0B]) + payload
                await self._client.write_gatt_char(RX_CHAR_UUID, full_payload, response=True)
                self.log.emit(f"[BLE][ITS] BORDER sent: ({x:.2f}, {y:.2f})")
            except Exception as e:
                self.log.emit(f"[BLE][ITS][BORDER][ERR] {e}")

        self._loop.call_soon_threadsafe(lambda: asyncio.create_task(_send()))

    # --- Private methods ---
    def _cleanup(self) -> None:
        """Cleanup resources on shutdown."""
        try:
            if self._client and self._client.is_connected:
                self._loop.run_until_complete(self._client.disconnect())
        except Exception:
            pass
        
        try:
            self._loop.stop()
            self._loop.close()
            self._last_rate_bps = 0.0
            self._pid.reset()
            self._ewma_rate_bps = None
        except Exception:
            pass
        
        self.disconnected.emit()

    async def _main(self) -> None:
        """Main BLE worker loop with connection management."""
        backoff = 1.0
        
        while not self._stop_evt.is_set():
            try:
                self.log.emit("[BLE] Scanning by service UUID...")
                addr = await self._find_addr(timeout=8.0)
                
                if not addr:
                    self.log.emit("[BLE] Device not found.")
                    await self._sleep_or_poke(backoff)
                    backoff = min(backoff * 1.5, 5.0)
                    continue
                    
                backoff = 1.0
                await self._handle_connection(addr)
                
            except Exception as e:
                self.log.emit(f"[BLE][Loop][ERR] {e}")
                await self._sleep_or_poke(1.0)

    async def _handle_connection(self, addr: str) -> None:
        """Handle single BLE connection session."""
        client = BleakClient(addr)
        
        try:
            await client.connect()
            if not client.is_connected:
                self.log.emit("[BLE][ERR] Connect failed.")
                await self._sleep_or_poke(1.0)
                return

            self._client = client
            self.connected.emit()
            self.log.emit(f"[BLE] Connected: {addr}")

            # Start notifications
            await self._start_notifications(client)
            
            # Reset statistics window
            self._reset_statistics()

            # Main communication loop
            await self._communication_loop(client)
            
        except Exception as e:
            self.log.emit(f"[BLE][ERR] {e}")
        finally:
            await self._cleanup_connection(client)

    async def _start_notifications(self, client: BleakClient) -> None:
        """Start BLE characteristic notifications."""
        async def _try_start(uuid, handler, label):
            try:
                await client.start_notify(uuid, handler)
                return True
            except Exception as e:
                self.log.emit(f"[BLE] start_notify {label} failed: {e}")
                # Retry once after a short delay in case the service isn't ready yet
                try:
                    await asyncio.sleep(0.3)
                    await client.start_notify(uuid, handler)
                    self.log.emit(f"[BLE] start_notify {label} retry OK")
                    return True
                except Exception as e2:
                    self.log.emit(f"[BLE] start_notify {label} retry failed: {e2}")
                    return False

        await _try_start(IMG_INFO_CHAR_UUID, self._img_info_handler, "IMG_INFO")
        await _try_start(TX_CHAR_UUID, self._tx_handler, "TX")

        # Optional RSSI notifications if the peripheral provides a dedicated characteristic
        try:
            await client.start_notify(RSSI_CHAR_UUID, self._rssi_handler)
            self.log.emit("[BLE] RSSI notify enabled")
        except Exception:
            # Older firmware might not expose the RSSI characteristic; fall back to get_rssi()
            pass

    async def _communication_loop(self, client: BleakClient) -> None:
        """Main communication loop with statistics and control."""
        last_stats_time = time.monotonic()
        
        while not self._stop_evt.is_set() and client.is_connected:
            # Check for stats update every iteration (minimal overhead)
            now = time.monotonic()
            if (now - self._win_t0) >= self._print_every:
                await self._process_statistics_window(client, now)
                last_stats_time = now
            
            # Yield control briefly to prevent blocking
            await asyncio.sleep(0.001)

    async def _process_statistics_window(self, client: BleakClient, now: float) -> None:
        """Process statistics window and perform control actions."""
        seconds = now - self._win_t0
        
        # Read RSSI if available
        await self._read_rssi(client)
        
        # Skip if no data in this window
        if self._bytes_in_window == 0 and self._frames_in_window == 0:
            self._win_t0 = now
            return
        
        # Calculate throughput
        kbps = (self._bytes_in_window * 8) / seconds / 1000.0
        fps = self._frames_in_window / seconds
        rate_bps = kbps * 1000.0
        self._last_rate_bps = rate_bps
        
        # Update EWMA
        self._update_ewma(rate_bps, seconds)
        
        # Log throughput
        self.log.emit(f"[BLE 1s] {kbps:7.2f} kbps, {fps:5.2f} fps")
        
        # Send throughput report
        await self._send_throughput_report(client, kbps)
        
        # TXP control
        if self._txp_enabled:
            await self._update_txp_control(client, rate_bps, seconds)
        
        # Reset window
        self._reset_window(now)

    async def _read_rssi(self, client: BleakClient) -> None:
        """Read RSSI value if supported (non-blocking with timeout)."""
        try:
            if hasattr(client, "get_rssi"):
                # Use timeout to prevent blocking if device is slow
                rssi = await asyncio.wait_for(client.get_rssi(), timeout=0.1)
                if isinstance(rssi, int):
                    self.rssi.emit(rssi)
                    self.log.emit(f"[BLE][RSSI] {rssi} dBm")
        except asyncio.TimeoutError:
            pass  # Skip if RSSI read times out
        except Exception as e:
            self.log.emit(f"[BLE][RSSI][ERR] {e}")

    def _update_ewma(self, rate_bps: float, seconds: float) -> None:
        """Update exponentially weighted moving average."""
        alpha = 1.0 - math.exp(-seconds / self._ewma_tau_sec)
        if self._ewma_rate_bps is None:
            self._ewma_rate_bps = rate_bps
        else:
            self._ewma_rate_bps += alpha * (rate_bps - self._ewma_rate_bps)

    async def _send_throughput_report(self, client: BleakClient, kbps: float) -> None:
        """Send throughput report to device (0x0A command)."""
        try:
            tp_payload = struct.pack('<f', float(kbps))
            # Use response=False for non-blocking send - faster throughput
            await client.write_gatt_char(RX_CHAR_UUID, bytes([0x0A]) + tp_payload, response=False)
            self.log.emit(f"[BLE][ITS] THROUGHPUT sent: {kbps:.2f} kbps")
        except Exception as e:
            self.log.emit(f"[BLE][ITS][THROUGHPUT][ERR] {e}")

    async def _update_txp_control(self, client: BleakClient, rate_bps: float, seconds: float) -> None:
        """Update transmission power control (non-blocking)."""
        target = self._rate_target_bps
        meas_bps = self._ewma_rate_bps if self._ewma_rate_bps is not None else rate_bps
        err = target - meas_bps
        delta = self._pid.step(err, seconds)
        
        self._txp_value = int(round(self._txp_value + delta))
        self._txp_value = max(self._txp_min, min(self._txp_value, self._txp_max))
        
        try:
            # payload = bytes([0x07, self._txp_value & 0xFF])
            # Use response=False for non-blocking write
            # await client.write_gatt_char(RX_CHAR_UUID, payload, response=False)
            self.log.emit(f"target={target / 1000:.0f} kbps -> txp={self._txp_value}")
        except Exception as e:
            self.log.emit(f"[BLE][TXP][ERR] {e}")

    def _reset_statistics(self) -> None:
        """Reset statistics counters."""
        self._win_t0 = time.monotonic()
        self._bytes_in_window = 0
        self._frames_in_window = 0

    def _reset_window(self, now: float) -> None:
        """Reset statistics window."""
        self._bytes_in_window = 0
        self._frames_in_window = 0
        self._win_t0 = now

    async def _cleanup_connection(self, client: BleakClient) -> None:
        """Cleanup connection resources."""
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

        self._client = None
        self._frame_expected = 0
        self._frame_buf = bytearray()
        self._write_pos = 0
        
        # Clear statistics and PID
        self._bytes_in_window = 0
        self._frames_in_window = 0
        self._win_t0 = 0.0
        self._last_rate_bps = 0.0
        self._pid.reset()

        self.disconnected.emit()
        self.log.emit("[BLE] Disconnected. Will retry...")

    async def _sleep_or_poke(self, seconds: float) -> None:
        """Sleep for specified time or until poked."""
        self._poke_evt.clear()
        try:
            await asyncio.wait_for(self._poke_evt.wait(), timeout=seconds)
        except asyncio.TimeoutError:
            pass

    async def _find_addr(self, timeout: float = 8.0) -> Optional[str]:
        """Find BLE device by service UUID."""
        def _filter(device, advertisement_data):
            uuids = advertisement_data.service_uuids or []
            return any((uuid or "").lower() == SERVICE_UUID.lower() for uuid in uuids)
        
        dev = await BleakScanner.find_device_by_filter(_filter, timeout=timeout)
        if dev:
            try:
                rssi = getattr(dev, 'rssi', 'NA')
                self.log.emit(f"[BLE][SCAN] found {dev.address} RSSI={rssi} dBm")
            except Exception:
                pass
            return dev.address
        return None

    # --- Frame assembly handlers ---
    def _parse_img_info_length(self, payload: bytes) -> int:
        """Parse frame length from IMG_INFO characteristic."""
        if len(payload) >= 5:
            n = int.from_bytes(payload[1:5], "little")
            if 64 <= n <= 2_000_000:
                return n
        if len(payload) >= 4:
            n = int.from_bytes(payload[0:4], "little")
            if 64 <= n <= 2_000_000:
                return n
        return 0

    def _img_info_handler(self, _sender, data: bytearray) -> None:
        """Handle IMG_INFO characteristic notifications."""
        size = self._parse_img_info_length(bytes(data))
        self._frame_expected = size
        self._write_pos = 0
        if size > 0:
            self._frame_buf = bytearray(size)
        else:
            self._frame_buf = bytearray()

    def _tx_handler(self, _sender, data: bytearray) -> None:
        """Handle TX characteristic notifications (frame data)."""
        chunk = bytes(data)
        self._bytes_in_window += len(chunk)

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
                    frame_bytes = bytes(self._frame_buf[:self._write_pos])
                    
                    # Skip validation in hot path for speed - trust network delivery
                    # Validation adds ~5-10ms overhead per frame
                    if not STRICT_MODE:
                        # Fast path: emit immediately
                        self._frames_in_window += 1
                        self.frame.emit(frame_bytes)
                    else:
                        # Strict mode: validate (slower but safer)
                        if ImageProcessor.is_valid_rgb565_size(frame_bytes):
                            self._frames_in_window += 1
                            self.frame.emit(frame_bytes)
                    
                    # Reset frame assembly
                    self._frame_expected = 0
                    self._frame_buf = bytearray()
                    self._write_pos = 0
                    break
        # In strict mode: ignore data without IMG_INFO

    def _rssi_handler(self, _sender, data: bytearray) -> None:
        """Handle RSSI notifications from the device (signed dBm)."""
        if not data:
            return
        try:
            rssi = struct.unpack("<b", bytes(data[:1]))[0]
            self._last_rssi = rssi
            self.rssi.emit(rssi)
            self.log.emit(f"[BLE][RSSI] {rssi} dBm (notify)")
        except Exception as e:
            self.log.emit(f"[BLE][RSSI][ERR] {e}")
