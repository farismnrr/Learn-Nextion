# TEENSY_ALL_TEST — Quick Guide (WSL + CLI)

## Branch yang Di-flash

| Repo | Branch | Keterangan |
| :--- | :--- | :--- |
| `FullFIll_Teensy` | `prod_02_02_049` | Firmware produksi Teensy 4.1 (terbaru) |
| `FullFill_ESP32S3` | `prod_02_01_035` | Firmware produksi ESP32-S3 Gateway (terbaru) |
| `TEENSY_ALL_TEST` | `feat/cli-logging-no-nextion` | Firmware test & kalibrasi CLI (tanpa Nextion) |

## 1. Attach USB Teensy ke WSL (PowerShell Admin)

1. Cek BUSID Teensy (cari VID `16c0:0483` Serial atau `16c0:0478` Bootloader):
   ```powershell
   usbipd list
   ```
2. Bind (sekali saja per mode; lakukan juga jika `16c0:0478` muncul saat bootloader):
   ```powershell
   usbipd bind --busid <BUSID>
   ```
3. Attach ke WSL (biarkan window PowerShell tetap terbuka):
   ```powershell
   usbipd attach --wsl --auto-attach --busid <BUSID>
   ```
4. Setup udev di WSL (sekali saja):
   ```bash
   sudo cp ~/.platformio/packages/tool-teensy/00-teensy.rules /etc/udev/rules.d/ && sudo udevadm control --reload-rules && sudo udevadm trigger
   ```

---

## 2. Build, Upload & Monitor (WSL)

Folder project: `/home/farismnrr/Projects/Learn-Nextion/projects/fullfill/TEENSY_ALL_TEST`

| Aksi | Command |
| :--- | :--- |
| **Build + Flash** | `pio run && ~/.platformio/packages/tool-teensy/teensy_loader_cli --mcu=TEENSY41 -s -v .pio/build/teensy41/firmware.hex` |
| **Flash saja** | `~/.platformio/packages/tool-teensy/teensy_loader_cli --mcu=TEENSY41 -s -v .pio/build/teensy41/firmware.hex` |
| **Serial Monitor** | `pio device monitor` |

**Catatan:**
- Tutup `pio device monitor` (`Ctrl+C`) sebelum flash.
- Jika muncul `Waiting for Teensy device...`, tekan tombol putih **Program** di Teensy 4.1 sekali.

---

## 3. Command CLI Interaktif (`115200` baud)

Channel (`<ch>`): `0` / `hot`, `1` / `normal`, `2` / `cold`.

| Command | Fungsi |
| :--- | :--- |
| `help` / `?` | Tampilkan daftar command |
| `0` / `monitor` | Masuk **Page 0** (tabel sensor monitor) |
| `1` / `calib [ch]` | Masuk **Page 1** (kalibrasi semua channel atau 1 channel, misal `calib hot`) |
| `2` / `enter` / *Enter* | Konfirmasi & lanjut langkah kalibrasi |
| `status` | Snapshot sensor (Page 0) atau tabel progress kalibrasi (Page 1) |
| `scale` | Tampilkan **calibration factor** aktif (`units/g`) |
| `tare [ch\|all]` | Nol-kan timbangan tertentu atau semua (default `all`) |
| `log [on\|off]` | Pause/resume log sensor per 1 detik |
| `sol <ch> <on\|off>` | Tes nyala/mati solenoid manual |
| `beep` | Tes bunyi buzzer |

---

## 4. Kalibrasi & Cek Calibration Factor

1. Ketik `calib hot` (atau `calib` untuk semua channel).
2. Kosongkan timbangan → tekan **Enter**.
3. Taruh **100g** → **Enter**, **200g** → **Enter**, **500g** → **Enter**.
4. Angkat semua beban → **Enter**.
5. Ketik `scale` untuk cek calibration factor baru (`units/g`).
6. Ketik `0` untuk kembali ke monitor.
7. Agar permanen setelah reboot, salin nilai `scale` ke `makeDispenser(...)` di `src/main.cpp` lalu flash ulang.

**Rumus koreksi cepat:**
```text
scale_baru = scale_lama * (berat_terbaca / berat_seharusnya)
```

---

## 5. Toggle Nextion

Di `src/main.cpp`:
- `#define USE_NEXTION 0` → Mode **CLI only** (tanpa layar Nextion)
- `#define USE_NEXTION 1` → Mode **Nextion + CLI** (kode Nextion tetap utuh, tidak dihapus)

---

## 6. Ganti WiFi, URL API & Scale Factor (Produksi)

### Ganti WiFi (`FullFill_ESP32S3`)
- **File:** `projects/fullfill/FullFill_ESP32S3/src/main.cpp` (baris 43–57)
- Ubah:
  ```cpp
  const char* ssid     = "NAMA_WIFI";
  const char* password = "PASSWORD_WIFI";
  ```
- Flash ulang ESP32-S3:
  ```bash
  cd /home/farismnrr/Projects/Learn-Nextion/projects/fullfill/FullFill_ESP32S3
  pio run -t upload --upload-port /dev/ttyACM1
  ```

### Ganti URL API (`FullFill_ESP32S3`)
- **File:** `projects/fullfill/FullFill_ESP32S3/lib/Cloud/CloudClient.cpp` (baris 21–26)
- Ubah `HOST_NAME` (dan `PATH_NAME_*` jika endpoint berubah):
  ```cpp
  String HOST_NAME = "https://110.35.82.92:443";
  ```
- Flash ulang ESP32-S3 dengan command di atas.

### Ganti Scale Factor Hasil Kalibrasi
Ambil nilai dari CLI `TEENSY_ALL_TEST` (`scale`), lalu masukkan ke:
- **Firmware Produksi (`FullFIll_Teensy`):** `projects/fullfill/FullFIll_Teensy/src/main.cpp` (baris 121 HOT, 133 Normal, 145 Cold) pada `.scaleFactors = ...` *(bulatkan ke integer, misal `-3975.103` → `-3975`)*.
- **Firmware Test (`TEENSY_ALL_TEST`):** `projects/fullfill/TEENSY_ALL_TEST/src/main.cpp` (baris 622–624) pada `makeDispenser(..., <scaleFactor>)`.
- *(Opsional)* Ganti Dispenser ID di `projects/fullfill/FullFIll_Teensy/platformio.ini` baris 29 (`-DDISPENSER_ID=\"2\"`).
- Flash ulang Teensy (`FullFIll_Teensy`):
  ```bash
  cd /home/farismnrr/Projects/Learn-Nextion/projects/fullfill/FullFIll_Teensy
  pio run && ~/.platformio/packages/tool-teensy/teensy_loader_cli --mcu=TEENSY41 -s -v .pio/build/teensy41/firmware.hex
  ```
