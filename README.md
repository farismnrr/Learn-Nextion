# Learn Nextion

Learning project: design a Nextion HMI in code, drive it from an ESP32-S3, and update both over WiFi.

| Folder | What is in it |
|---|---|
| `agent-harness/` | Python library and CLI that writes Nextion `.HMI` files and talks to displays |
| `projects/fullfill/` | 5" water dispenser UI (NX8048P050_011), light and dark themes |
| `projects/fullfill/esp32/` | PlatformIO firmware: demo screens, web console, OTA for the display and the board |
| `skills/` | Notes for coding agents on using the harness |

## Build the display project

```bash
cd agent-harness && python3 -m venv .venv && .venv/bin/pip install -e . pillow pytest && cd ..
cd projects/fullfill && ../../agent-harness/.venv/bin/python build_hmi.py
```

Open `out/GUI_Fullfill_V6.HMI` in Nextion Editor and compile it to get the `.tft`.

## Firmware

See [projects/fullfill/esp32/README.md](projects/fullfill/esp32/README.md). Copy
`include/secrets.example.h` to `include/secrets.h` first.

## Credits

The `.HMI` container format notes come from
[newmatik/nextion-hmi-writer](https://github.com/newmatik/nextion-hmi-writer) (MIT). Lato and Inter are
under the SIL Open Font License.
