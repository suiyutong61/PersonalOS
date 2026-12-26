# PersonOS provisional icon

This is a replaceable placeholder identity, not a final brand decision.

- `personos-icon.svg` — editable source, 1024×1024.
- `personos-icon.png` — full-size PNG.
- `personos-icon-256.png` — window/resource icon.
- `personos-icon.ico` — Windows executable icon with 16/24/32/48/64/128/256 sizes.

The mark uses the product accent blue (`#2F5FE0`), a white `P`, two progress
rules, and a green completion check. It is intentionally geometric so it stays
legible in the Windows taskbar at 16–32 px.

To replace it later, keep the filenames and dimensions; CMake and `main.cpp`
reference them directly. The SVG is the source of truth, while the ICO should
be regenerated from the final source with all listed sizes.
