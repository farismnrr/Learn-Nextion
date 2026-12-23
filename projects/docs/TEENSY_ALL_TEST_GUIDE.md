# TEENSY_ALL_TEST — Quick Guide (WSL + CLI)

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
