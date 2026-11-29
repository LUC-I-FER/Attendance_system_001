# Offline Wi-Fi Attendance & Enrollment System (ESP32-S3)

A fully offline, high-performance **Wi-Fi Attendance and Student Enrollment System** built for the **ESP32-S3**. It operates as a standalone Soft-AP with a Captive Portal, PSRAM-backed student storage, bitmask-based class enrollment, rolling-queue auto-disconnect (scaling to 60+ students), and a 5-tab Admin Web Dashboard with `PRESENT`/`ABSENT` CSV export.

---

## Key Features

- **100% Offline Operation:** Runs its own Wi-Fi Soft-AP (`College_Attendance_AP` at `192.168.4.1`) and wildcard Captive Portal DNS server with zero internet or external CDN dependencies.
- **High-Speed Memory Architecture:**
  - **PSRAM `StudentDB`:** Stores up to **1,000 students** in external 8 MB OPI PSRAM, persisted to `/db/students.bin` via power-loss-safe atomic `.tmp` write-and-rename operations.
  - **SRAM `ClassDB`:** Stores up to **32 classes** in internal SRAM (`/db/classes.bin`), assigning each class a permanent bit index (`0..31`) for `$O(1)$` bitwise enrollment verification.
- **60+ Student Scaling (Rolling-Queue Auto-Disconnect):**
  - Captures student MAC addresses directly from Wi-Fi association events (`ARDUINO_EVENT_WIFI_AP_STACONNECTED`).
  - Automatically deauthenticates student devices (`esp_wifi_deauth_sta`) 4 seconds after connecting in Attendance mode (and 3 seconds after submitting in Enroll mode) to continuously free the ESP32's 10-station Soft-AP limit.
- **Role-Based Smart Routing & Security:**
  - **Trusted Admin MAC:** Never logged as a student, never auto-disconnected, and automatically routed to `/admin.html` at `/`.
  - **Dual-Layer Protection:** All Admin pages and REST APIs allow the trusted Admin MAC immediately and fall back to **HTTP Basic Auth** (username/password) for any other device.
  - **Dynamic Student Routing:** Students visiting `/` automatically receive `/enroll.html` during **Enroll** mode, `/index.html` (confirmation) during **Start** mode, or an idle notice when **Stopped**.
- **5-Tab Admin Dashboard (`admin.html`):**
  1. **Session Control:** Start attendance, start self-enrollment (with live student-added notifications), or stop the session. Automatically clears previous MACs when switching classes.
  2. **Add Class:** Create new classes with name, code, and schedule.
  3. **Delete Class:** Remove a class and automatically clear its bit from all student records.
  4. **Download CSV:** Exports `/logs/<date>_<classCode>.csv` listing **all enrolled students** marked as either `PRESENT` or `ABSENT`.
  5. **Students:** Searchable, expandable list showing each student's Roll Number, Name, MAC address, and enrolled classes decoded from their 32-bit `classMask`.
- **FreeRTOS Thread Safety:** Protected with FreeRTOS mutexes (`xSemaphoreCreateMutex`) and critical-section spinlocks (`portMUX_TYPE`) across the Wi-Fi driver, `AsyncTCP`, and main `loop()` tasks.

---

## Hardware Requirements

- **Board:** ESP32-S3-DevKitC-1 (or compatible ESP32-S3 board)
- **Flash:** 16 MB (with custom `partitions.csv` allocating ~9.9 MB to LittleFS)
- **PSRAM:** 8 MB OPI PSRAM
- **USB Data Cable:** USB-C cable capable of data transfer

---

## Project Structure

```text
college_attendace_system/
├── data/                         # Web UI files uploaded to LittleFS
│   ├── admin.html                # 5-Tab Admin Dashboard
│   ├── enroll.html               # Student Self-Enrollment Form (EDIT_MODE)
│   ├── index.html                # Attendance Confirmation Page (SESSION_MODE)
│   └── verify.html               # Attendance Verification Utility Page
├── src/
│   ├── main.cpp                  # Hardware checks, initialization, routing
│   ├── student_db/
│   │   └── student_db.h          # PSRAM StudentDB + atomic LittleFS storage
│   ├── class_db/
│   │   └── class_db.h            # SRAM ClassDB + 32-bit allocation
│   ├── admin_logger/
│   │   └── admin_logger.h        # Session controller, MAC buffer, CSV export
│   └── wifi_manager/
│       └── wifi_manager.h        # Soft-AP, Captive Portal, REST APIs, auto-kick
├── partitions.csv                # Custom 16 MB flash partition table
└── platformio.ini                # PlatformIO build & library configuration
```

---

## Configuration Before Building

Open `src/main.cpp` and update your Admin credentials and trusted device MAC address:

```cpp
// Format: setAdminAccount("username", "password", "AA:BB:CC:DD:EE:FF")
adminLogger.setAdminAccount("admin", "pass1234", "2A:AE:88:F5:96:9B");
```

> **Note:** On modern Android/iOS devices, disable **Randomized MAC** (set to "Use phone/device MAC") for the `College_Attendance_AP` network on your Admin phone/laptop so the ESP32-S3 consistently recognizes your Admin MAC.

---

## PlatformIO Terminal Setup (Windows & Linux)

You can use PlatformIO directly from your system terminal (`PowerShell`, `CMD`, or `Bash`/`Zsh`) even if you already installed the **PlatformIO IDE** extension in VS Code.

### Option A: Windows Setup

#### 1. If you already have PlatformIO installed in VS Code (Add `pio` to PATH)
VS Code installs PlatformIO CLI inside your user profile. Add it to your Windows `PATH` so `pio` works in any terminal:

1. Press **Win + S**, search for **"Edit the system environment variables"**, and open it.
2. Click **Environment Variables...**
3. Under **User variables**, select **Path** and click **Edit**.
4. Click **New** and add:
   ```text
   %USERPROFILE%\.platformio\penv\Scripts
   ```
5. Click **OK** on all windows, then open a **new** PowerShell or Command Prompt and verify:
   ```powershell
   pio --version
   ```

#### 2. If you do NOT have PlatformIO installed yet (Standalone CLI)
1. Install **Python 3.10+** from [python.org](https://www.python.org/downloads/) (check **"Add Python to PATH"** during installation).
2. Open PowerShell and run:
   ```powershell
   python -m pip install -U platformio
   ```
3. Verify the installation:
   ```powershell
   pio --version
   ```

#### 3. Windows USB Serial Drivers
- If your ESP32-S3 board uses a **CP2102** or **CH340** USB-to-UART bridge and does not show up under **Device Manager -> Ports (COM & LPT)**, install the corresponding Silicon Labs CP210x or WCH CH340 driver.
- If using the ESP32-S3's native USB port, Windows 10/11 detects it automatically.

---

### Option B: Linux Setup (Ubuntu / Debian / Arch / Fedora)

#### 1. If you already have PlatformIO installed in VS Code (Add `pio` to PATH)
Add PlatformIO's virtual environment `bin` directory to your shell profile (`~/.bashrc` or `~/.zshrc`):

```bash
echo 'export PATH="$HOME/.platformio/penv/bin:$PATH"' >> ~/.bashrc
source ~/.bashrc
pio --version
```
*(Replace `~/.bashrc` with `~/.zshrc` if you use Zsh.)*

#### 2. If you do NOT have PlatformIO installed yet (Standalone CLI)
Install Python and `pip` (if missing), then install PlatformIO Core:

```bash
# Ubuntu / Debian
sudo apt update && sudo apt install -y python3 python3-venv python3-pip git

# Install PlatformIO Core via official script
curl -fsSL -o get-platformio.py https://raw.githubusercontent.com/platformio/platformio-core-installer/master/get-platformio.py
python3 get-platformio.py

# Add to PATH
echo 'export PATH="$HOME/.platformio/penv/bin:$PATH"' >> ~/.bashrc
source ~/.bashrc
pio --version
```

#### 3. Linux USB Serial Permissions (Required to Upload)
To avoid `Permission denied: '/dev/ttyUSB0'` or `'/dev/ttyACM0'`, add your user to the serial group and install PlatformIO's udev rules:

```bash
# Ubuntu / Debian / Fedora
sudo usermod -aG dialout $USER

# Arch Linux (uses uucp instead of dialout)
# sudo usermod -aG uucp $USER

# Install PlatformIO udev rules
curl -fsSL https://raw.githubusercontent.com/platformio/platformio-core/develop/platformio/assets/system/99-platformio-udev.rules | sudo tee /etc/udev/rules.d/99-platformio-udev.rules
sudo udevadm control --reload-rules
sudo udevadm trigger
```
> **Important:** Log out and log back in (or reboot) for the group change to take effect.

---

## Terminal Commands (Compile, Upload & Monitor)

Navigate to the project root folder first:
```bash
cd college_attendace_system
```

### 1. Check Connected Board / Port
```bash
pio device list
```
*(Windows shows `COM3`, `COM4`, etc. Linux shows `/dev/ttyACM0` or `/dev/ttyUSB0`.)*

### 2. Compile Firmware Only
```bash
pio run
```

### 3. Upload Firmware to ESP32-S3
```bash
pio run -t upload
```

### 4. Build & Upload LittleFS Web Files (`data/` folder)
**Run this on first setup and whenever you modify any `.html` file in `data/`:**
```bash
pio run -t uploadfs
```

### 5. Open Serial Monitor (115200 baud)
```bash
pio device monitor
```
*(Press `Ctrl + C` to exit the serial monitor.)*

### 6. All-in-One Command (Flash Firmware + LittleFS + Open Monitor)
```bash
pio run -t upload && pio run -t uploadfs && pio device monitor
```

### 7. Specifying a Specific Port (Optional)
If PlatformIO does not auto-detect the port, pass `--upload-port` (or `--port` for monitor):
```bash
# Windows example
pio run -t upload --upload-port COM4
pio run -t uploadfs --upload-port COM4
pio device monitor --port COM4 --baud 115200

# Linux example
pio run -t upload --upload-port /dev/ttyACM0
pio run -t uploadfs --upload-port /dev/ttyACM0
pio device monitor --port /dev/ttyACM0 --baud 115200
```

### 8. Clean Build Artifacts
```bash
pio run -t clean
```

---

## Usage Guide

1. **Power on the ESP32-S3** and verify in the Serial Monitor that Flash (16 MB), PSRAM (8 MB), LittleFS, and `College_Attendance_AP` initialized cleanly.
2. **Connect the Admin Device** to `College_Attendance_AP` and open `http://192.168.4.1/` (or `http://192.168.4.1/admin` from any non-Admin device using Basic Auth).
3. **Create a Class (Tab 2):** Add a class (e.g., `Data Structures`, code `CS101`, `09:00`–`10:00`).
4. **Enroll Students (Tab 1 -> Enroll):**
   - Select `CS101` and click **Enroll**.
   - Students connect to `College_Attendance_AP`; their captive portal opens `/enroll.html`.
   - Students enter their Name and Roll Number and submit. Their MAC is captured automatically, saved in a single atomic flash write, shown in the Admin notification banner, and their device is auto-disconnected 3 seconds later.
5. **Take Attendance (Tab 1 -> Start):**
   - Select `CS101` and click **Start**.
   - Students connect to `College_Attendance_AP`; their MAC is logged immediately, they see `/index.html` ("Attendance Captured"), and they are auto-disconnected 4 seconds later to free AP slots.
6. **Stop & Export (Tab 1 -> Stop, Tab 4 -> Download):**
   - Click **Stop** when attendance is complete.
   - Open **Tab 4 (Download)**, pick the class and date, and click **Download CSV** to save `<date>_<classCode>.csv` with all enrolled students marked `PRESENT` or `ABSENT`.
7. **Inspect Students (Tab 5 -> Students):**
   - Search by Roll Number or Name and click any student row to expand their MAC address and enrolled classes.

---

## REST API Overview

| Method | Endpoint | Access | Description |
| :--- | :--- | :--- | :--- |
| `GET` | `/` | Public (Smart) | Serves `admin.html` (Admin), `enroll.html` (Enroll), `index.html` (Start), or idle notice |
| `POST` | `/api/student/enroll` | Public (`EDIT_MODE`) | Self-enrolls student (`name`, `roll`) using auto-detected client MAC |
| `GET` | `/api/classes` | Admin | Lists all classes (`code`, `name`, `active`, `bit`) |
| `GET` | `/api/students` | Admin | Streams all students (`roll`, `name`, `mac`, `mask`) |
| `POST` | `/api/session/control` | Admin | Controls session (`action=start\|enroll\|stop`, `code`) |
| `GET` | `/api/enroll/status` | Admin | Polls latest enrolled student and session count |
| `POST` | `/api/class/add` | Admin | Creates a class (`name`, `code`, `start`, `end`) |
| `POST` | `/api/class/delete` | Admin | Deletes a class (`code`) and clears its bit from all students |
| `GET` | `/api/export` | Admin | Generates and downloads CSV (`?code=CS101&date=2026-11-29`) |
| `GET` | `/api/status` | Admin | Returns current mode, captured MAC count, and active class |
| `POST` | `/api/verify` | Admin | Cross-checks captured MACs against active class bitmask |
| `POST` | `/api/clear` | Admin | Clears the in-memory `capturedMacs` session buffer |

---

## Troubleshooting

- **ESP32-S3 fails to enter upload mode:** Hold the **BOOT** button, press and release **RST**, then release **BOOT** and run `pio run -t upload`.
- **Web pages show 404 Not Found:** Run `pio run -t uploadfs` to flash the `data/` directory into LittleFS.
- **Admin device gets student page instead of Admin Dashboard:** Check the Serial Monitor to see the MAC address connecting, ensure Randomized MAC is disabled for `College_Attendance_AP` on your Admin device, and update `setAdminAccount()` in `src/main.cpp`.
- **Linux `Permission denied` on `/dev/ttyACM0`:** Ensure you added your user to `dialout` (or `uucp` on Arch) and logged out/back in.