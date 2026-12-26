# User Guide: External Spool Scanner & Buffer

Access the web interface at `http://k1c-ext.local` or via the controller IP.

## 1. First-Time Wi-Fi Setup
1. Connect to the fallback hotspot `K1C_EXT_RFID` (password: `password`).
2. Browse to `http://10.1.0.1` and open the settings menu.
3. Save your home Wi-Fi, printer IP, and Spoolman server details.

## 2. Daily Operation
- **Insert Filament:** Triggers `GPIO3` (`PA4`) and starts a 30-second cyan NFC scan window.
- **Scan & Sync:** Reads tag data via PN532, updates the LED color, and sends spool info to port `8088`.
- **Remove Filament:** Drops `GPIO3` low, clearing the active spool and resetting Spoolman storage.

## 3. Dashboard & Configuration
- **Home Screen:** Shows brand, material, remaining weight, color, and manual or Spoolman spool selection.
- **Network & Hosts:** Configure fallback AP, home Wi-Fi, mDNS hostname, printer IP (`8088`), and Spoolman (`7912`).

## 4. Wireless Buffer Configurator
Configure the buffer over Wi-Fi UART (`115200` baud) without USB cables:
- **Presets:** `Read Current` fetches flash values; `CFS-C + Y` sets `300 mm` splitter and `450 mm` collision; `Single Spool` zeroes both.
- **Motion & Current:** Adjust feed speed (`55 mm/s`), full retract (`1000 mm`), slip offset (`20 mm`), ramp time (`500 ms`), short press (`600 ms`), driver current (`600 mA`), and manual (`0`) or auto (`1`) insert mode.
- **Flash & Bootloader:** `Save` writes to STM32 flash; `Defaults` resets parameters; `Select .bin` + `Flash LLL FW` updates firmware via `AN3155`.

## 5. OTA & Database Maintenance
- **ESP32-C3 OTA:** Upload compiled `.bin` files directly through the web updater.
- **Material Database:** Sync `/idmap.txt` from the printer or Spoolman, upload a custom `material_database.json`, or reset defaults.
