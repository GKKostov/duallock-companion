# DualLock — Windows Demo Setup & Startup Guide

Dual-factor workstation lock system using:
1. **NFC Card** read by a **Flipper Zero** over USB (`harness.exe`)
2. **Smartphone Proximity** via **BLE GATT `PING`/`PONG`** (`ble_bridge.py` + `DualLock` Android app)

Both must be active for the Windows 11 session to stay unlocked.

---

## What You Need on the Demo Windows 11 Laptop

1. **Python 3.9+** installed (during setup, check **"Add python.exe to PATH"**)
2. **Bluetooth turned ON** in Windows Settings
3. **Flipper Zero** connected via USB cable (with the `usb_nfc` app/firmware)
4. **Samsung S25 Ultra** with the `DualLock` APK installed

---

## One-Time Setup on the Demo Laptop (2 Minutes)

### 1. Check the Flipper Zero COM Port
1. Plug the Flipper Zero into the laptop via USB.
2. **Close qFlipper** if it is open (qFlipper locks the COM port so the harness cannot read it).
3. Open **Device Manager** → expand **Ports (COM & LPT)** → note the Flipper's port (for example `COM3` or `COM4`).
4. Open `config.ini` in Notepad and verify these two lines:
   ```ini
   FLIPPER_COM_PORT=\\.\COM3
   AUTHORIZED_CARD_ID=FLIP_CARD_002
   ```
   *(Change `COM3` to match your laptop's port if different.)*

### 2. Install the BLE Python Dependency
Open a terminal in this folder and run (or just let `launch.bat` do it automatically on first run):
```bat
pip install -r requirements.txt
```

### 3. Make Sure `harness.exe` Is Up-to-Date
If you downloaded this folder from the **GitHub Actions `DualLock-Windows-Bundle`** artifact, `harness.exe` is already compiled with the BLE fix.

If you copied the source folder directly and `gcc` (MinGW-w64) is installed on the demo PC, `launch.bat` will automatically recompile `harness.exe` when needed (or run `mingw32-make`).

---

## How to Start the Demo

1. **On the Phone (Samsung S25 Ultra):**
   - Open **DualLock**
   - Tap **▶ Start Presence** (the status dot turns **yellow / ADVERTISING**)
   - *(One-time phone tip: Settings → Apps → DualLock → Battery → **Unrestricted**)*

2. **On the Windows 11 Laptop:**
   - Double-click **`launch.bat`** (or run `launch.bat --dry-run` to test without actually locking Windows)
   - Two windows will open:
     - **DualLock BLE Bridge** (`ble_bridge.py`) — scans and connects to the phone (`✅ BLE connected` / `← PONG`)
     - **NFC Harness** (`harness.exe`) — connects to Flipper Zero on COM port (`PONG verified`)

3. **Place the NFC Card on the Flipper Zero:**
   - The harness verifies both factors and prints `Dual-Presence verified. Session UNLOCKED`.
   - The phone app switches to **🟢 CONNECTED** and shows live `PINGs` incrementing.

---

## Demo Scenarios to Show

| Scenario | Action | Expected Result |
| :--- | :--- | :--- |
| **Walk away with card** | Remove NFC card from Flipper Zero | Locks in ~1 second (`NFC_REMOVED`) |
| **Walk away with phone (card left on desk)** | Walk out of BLE range or turn off Bluetooth on phone | No `PONG` for 5 seconds → locks (`No PONG -> LOCKING`) |
| **Manual revoke from phone** | Tap **🔒 LOCK WORKSTATION NOW** in the app | Locks immediately (`LOCK_NOW`) |

---

## Troubleshooting

- **`COM3` fails to open / Flipper not ready:** Close **qFlipper**, unplug/replug Flipper USB, and confirm the port number in Device Manager matches `FLIPPER_COM_PORT` in `config.ini`.
- **BLE Bridge doesn't find the phone:** Make sure Windows Bluetooth is ON, the phone app shows **ADVERTISING**, and Location/Bluetooth permissions are granted on the phone.
- **Test without locking your laptop:** Run `launch.bat --dry-run` in Command Prompt.
