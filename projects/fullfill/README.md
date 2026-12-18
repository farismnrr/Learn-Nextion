# FullFill dispenser HMI (NX8048P050_011, light and dark)

```bash
../../agent-harness/.venv/bin/python build_hmi.py      # -> out/GUI_Fullfill_V7.HMI
```

Open the `.HMI` in Nextion Editor and compile it to get the `.tft`.

The artwork comes from the `fullfill_nextion_v7_dual_theme` design package. After it changes:

1. `../../agent-harness/.venv/bin/python -I make_assets.py <extracted package>` writes `assets/`.
2. Import `assets/*.png` into any Nextion Editor project and save it.
3. `../../agent-harness/.venv/bin/python import_pictures.py <that project.HMI>` writes `pictures/`.

The QR page (`page_pay`) shows `assets/qr.png`, a picture: `esp32/.venv/bin/python make_qr.py matrix`
writes the code's modules for the web page (`esp32/web/art/qr.json`), and
`../../agent-harness/.venv/bin/python make_qr.py pictures` draws the Nextion pictures. It encodes a
fixed sentence that says it is a simulation, not a payment. `make_assets.py` clears `assets/`, so run
`make_qr.py pictures` after it, then import and harvest as above.

Firmware and web console: [esp32/](esp32/README.md).
