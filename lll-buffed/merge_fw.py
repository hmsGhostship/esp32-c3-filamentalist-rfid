from pathlib import Path

APP_DIR = Path(__file__).parent          # ...\esp32-c3-filamentalist-rfid\lll-buffed
ROOT = APP_DIR.parent                    # ...\esp32-c3-filamentalist-rfid
BL_DIR = ROOT / "FLY-LLL-Bootloader" / ".pio" / "build"
APP_BIN = APP_DIR / ".pio" / "build" / "fly_buffer_f072c8" / "firmware.bin"
OUT_BIN = ROOT / "initial_full_flash_0x08000000.bin"

APP_OFFSET = 0x3000  # 12 KB

bl_candidates = list(BL_DIR.rglob("firmware.bin"))
if not bl_candidates:
    raise FileNotFoundError(f"Keine firmware.bin in {BL_DIR} gefunden. Wurde FLY-LLL-Bootloader schon gebaut?")
BL_BIN = bl_candidates[0]

if not APP_BIN.exists():
    raise FileNotFoundError(f"Keine firmware.bin in {APP_BIN} gefunden. Wurde lll-buffed schon gebaut?")

bl = BL_BIN.read_bytes()
app = APP_BIN.read_bytes()

if len(bl) > APP_OFFSET:
    raise ValueError(f"Bootloader zu groß: {len(bl)} Bytes (max. {APP_OFFSET} Bytes)")

merged = bl + (b"\xFF" * (APP_OFFSET - len(bl))) + app
OUT_BIN.write_bytes(merged)

print(f"OK: {OUT_BIN}")
print(f"    BL  : {BL_BIN} ({len(bl)} B)")
print(f"    App : {APP_BIN} ({len(app)} B)")
print(f"    Ges : {len(merged)} B")