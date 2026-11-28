#!/usr/bin/env python3
"""
DualLock BLE Bridge for Windows 11
===================================
Connects to the DualLock Android companion app via BLE GATT PING/PONG.
Writes ble_status.txt  → "CONNECTED" / "DISCONNECTED"  for harness.exe.
Calls LockWorkStation() directly on LOCK_NOW or grace-period expiry.

Usage:  python ble_bridge.py [--dry-run]
"""

import asyncio
import os
import struct
import time
import ctypes
import sys
import logging
import argparse
from pathlib import Path

try:
    from bleak import BleakScanner, BleakClient
    from bleak.backends.characteristic import BleakGATTCharacteristic
except ImportError:
    print("ERROR: bleak not installed.\n  Run: pip install bleak\n")
    sys.exit(1)

# ── Configuration (must match GattProfile.kt) ────────────────────────────────
SERVICE_UUID   = "4a4b0001-1234-5678-abcd-ef0123456789"
PING_CHAR_UUID = "4a4b0002-1234-5678-abcd-ef0123456789"
PONG_CHAR_UUID = "4a4b0003-1234-5678-abcd-ef0123456789"
DEVICE_NAME    = "DualLock"

PING_INTERVAL_S  = 1.0    # Send PING every 1 second
GRACE_PERIOD_S   = 5.0    # Lock if no PONG for this long
SCAN_TIMEOUT_S   = 10.0   # BLE scan window per attempt
RECONNECT_WAIT_S = 3.0    # Pause between sessions

STATUS_OK       = 0x00
STATUS_LOCK_NOW = 0x01

STATUS_FILE = Path(__file__).parent / "ble_status.txt"

# ── Logging ───────────────────────────────────────────────────────────────────
logging.basicConfig(
    level=logging.INFO,
    format="[%(asctime)s] [BLE] %(message)s",
    datefmt="%H:%M:%S",
    handlers=[
        logging.StreamHandler(sys.stdout),
    ]
)
log = logging.getLogger("ble_bridge")

# ── Shared session state (written by PONG notification callback) ──────────────
_last_pong_monotonic: float = 0.0
_last_pong_seq: int = -1
_lock_now_requested: bool = False
_session_alive: bool = False

# ── OS helpers ────────────────────────────────────────────────────────────────
_dry_run: bool = False

def write_status(status: str) -> None:
    """Atomically write CONNECTED or DISCONNECTED to ble_status.txt (read by harness.exe)."""
    tmp_file = STATUS_FILE.with_suffix(".tmp")
    try:
        tmp_file.write_text(status + "\n", encoding="ascii")
        os.replace(tmp_file, STATUS_FILE)
        log.info(f"ble_status.txt  <- {status}")
    except OSError as exc:
        log.warning(f"Cannot write status file: {exc}")

def lock_workstation() -> None:
    """Call Win32 LockWorkStation(). Harmless if already locked."""
    if _dry_run:
        log.warning("🔒 [DRY-RUN] Would call LockWorkStation()")
        return
    if sys.platform == "win32":
        result = ctypes.windll.user32.LockWorkStation()
        if result:
            log.warning("🔒 LockWorkStation() triggered")
        else:
            log.error("LockWorkStation() failed — are you running on a physical session?")
    else:
        log.warning("🔒 [non-Windows] LockWorkStation() skipped")

# ── PONG notification callback (runs on bleak internal thread) ────────────────
def _on_pong(characteristic: BleakGATTCharacteristic, data: bytearray) -> None:
    global _last_pong_monotonic, _last_pong_seq, _lock_now_requested

    if len(data) < 5:
        log.debug(f"Short PONG ({len(data)} B) ignored")
        return

    seq    = struct.unpack_from("<I", data, 0)[0]
    status = data[4]
    bat    = data[5] if len(data) > 5 else 0

    _last_pong_monotonic = time.monotonic()
    _last_pong_seq       = seq

    status_str = "LOCK_NOW" if status == STATUS_LOCK_NOW else "OK"
    log.info(f"← PONG  seq={seq:>6}  status={status_str}  bat={bat}%")

    if status == STATUS_LOCK_NOW:
        _lock_now_requested = True

def _on_disconnect(client: BleakClient) -> None:
    global _session_alive
    _session_alive = False
    write_status("DISCONNECTED")
    log.info(f"⚡ BLE disconnected ({client.address})")

# ── Scanner ───────────────────────────────────────────────────────────────────
async def _find_device():
    """Scan for DualLock by name or service UUID."""
    log.info(f'🔍 Scanning for "{DEVICE_NAME}" (timeout={SCAN_TIMEOUT_S}s)…')

    def _match(dev, adv):
        name_ok = (dev.name or "").strip() == DEVICE_NAME
        svc_ok  = SERVICE_UUID.lower() in [str(u).lower() for u in (adv.service_uuids or [])]
        return name_ok or svc_ok

    device = await BleakScanner.find_device_by_filter(_match, timeout=SCAN_TIMEOUT_S)
    if device:
        log.info(f"📱 Found: {device.name}  addr={device.address}")
    else:
        log.info("   Not found this scan window.")
    return device

# ── PING/PONG session ─────────────────────────────────────────────────────────
async def _run_session(device) -> None:
    """Single connected session: PING loop + grace-period watchdog."""
    global _last_pong_monotonic, _last_pong_seq, _lock_now_requested, _session_alive

    log.info(f"🔗 Connecting to {device.address}…")
    async with BleakClient(device, disconnected_callback=_on_disconnect) as client:
        log.info("✅ BLE connected")

        # Discover & verify characteristics
        ping_char = client.services.get_characteristic(PING_CHAR_UUID)
        pong_char = client.services.get_characteristic(PONG_CHAR_UUID)
        if not ping_char or not pong_char:
            log.error("❌ DualLock GATT characteristics not found — wrong device?")
            return

        # Subscribe to PONG notifications
        await client.start_notify(PONG_CHAR_UUID, _on_pong)
        log.info("✅ Subscribed to PONG notifications")

        # Initialise session state
        _last_pong_monotonic = time.monotonic()   # give grace period from connect
        _last_pong_seq       = 0
        _lock_now_requested  = False
        _session_alive       = True

        write_status("CONNECTED")

        seq = 0
        while _session_alive:
            # ── Check Lock Now ────────────────────────────────────────────
            if _lock_now_requested:
                _lock_now_requested = False
                log.warning("🔒 LOCK_NOW from phone — locking immediately")
                write_status("DISCONNECTED")
                lock_workstation()
                return

            # ── Send PING ─────────────────────────────────────────────────
            ts_ms = int(time.time() * 1000) & 0xFFFF_FFFF
            ping_data = struct.pack("<II", seq, ts_ms)
            try:
                await client.write_gatt_char(PING_CHAR_UUID, ping_data, response=False)
                log.debug(f"→ PING  seq={seq:>6}")
            except Exception as exc:
                log.warning(f"PING write error: {exc}")
                break

            seq += 1
            for _ in range(int(PING_INTERVAL_S * 10)):
                if _lock_now_requested or not _session_alive:
                    break
                await asyncio.sleep(0.1)

            # ── Grace-period check ────────────────────────────────────────
            silent_s = time.monotonic() - _last_pong_monotonic
            if silent_s > GRACE_PERIOD_S:
                log.warning(
                    f"⚠️  No PONG for {silent_s:.1f}s  (grace={GRACE_PERIOD_S}s) → LOCKING"
                )
                write_status("DISCONNECTED")
                lock_workstation()
                return

        write_status("DISCONNECTED")
        log.info("Session ended.")

# ── Main loop ─────────────────────────────────────────────────────────────────
async def main() -> None:
    log.info("=" * 60)
    log.info("  DualLock BLE Bridge v1.0")
    log.info(f"  Service UUID   : {SERVICE_UUID}")
    log.info(f"  Ping interval  : {PING_INTERVAL_S}s")
    log.info(f"  Grace period   : {GRACE_PERIOD_S}s")
    log.info(f"  Status file    : {STATUS_FILE}")
    log.info(f"  Dry-run        : {_dry_run}")
    log.info("=" * 60)
    log.info("Open DualLock on your Samsung S25 Ultra and tap [Start Presence]")
    log.info("")

    write_status("DISCONNECTED")

    while True:
        try:
            device = await _find_device()
            if device:
                try:
                    await _run_session(device)
                except Exception as exc:
                    log.error(f"Session error: {exc}")
                finally:
                    write_status("DISCONNECTED")
                    log.info(f"⏳ Reconnecting in {RECONNECT_WAIT_S}s…")
                    await asyncio.sleep(RECONNECT_WAIT_S)
            else:
                log.info("⏳ Retrying scan in 5s…")
                await asyncio.sleep(5)

        except KeyboardInterrupt:
            break
        except Exception as exc:
            log.error(f"Unexpected error: {exc}")
            await asyncio.sleep(2)

    write_status("DISCONNECTED")
    log.info("BLE bridge stopped.")

# ── Entry point ───────────────────────────────────────────────────────────────
if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="DualLock BLE Bridge")
    parser.add_argument("--dry-run", action="store_true",
                        help="Log lock events but do NOT call LockWorkStation()")
    args = parser.parse_args()
    _dry_run = args.dry_run

    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
