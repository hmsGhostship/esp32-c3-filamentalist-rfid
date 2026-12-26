# K1C External Spool Hardware (ESP32-C3 RFID & FLY-LLL Plus & Filamentalist_Classic_Rewinder)

Multi-root PlatformIO workspace combining the **ESP32-C3 SuperMini RFID / UART Controller** and the **FLY-LLL Plus (`lll-buffed`)** filament buffer firmware for Creality K1 / K1C / K1 Max setups.

## Repository Structure

- `ESP32_C3_External_Spool_RFID/` – ESP32-C3 firmware (NFC/RFID reader, Spoolman & Moonraker sync, Web UI, UART bridge to FLY-LLL Plus)
- `lll-buffed/` – STM32F072 firmware for the FLY-LLL Plus buffer with UART command interface
- `k1c-external-spool.code-workspace` – VS Code multi-root workspace for both PlatformIO projects
- `Filamentalist_Classic_Rewinder/` – 3D-printable hardware & modified mechanical parts based on the Filamentalist Classic Rewinder (adapted for RFID reader & FLY-LLL Plus mounting)
- `ExtSpool-RFID-Bridge_PCB_V2/` – KiCad PCB design files (schematics, layout, and production files) for the ESP32-C3 RFID & UART bridge board

## Web UI Deep-Links (Companion Dashboard Integration)

- `/` – Main RFID & Spoolman view
- `/?open=config` – Wi-Fi, Printer & Spoolman setup modal
- `/?open=lll` – FLY-LLL Plus configurator & DFU update modal
- `/?open=db` – Material database updater modal
- `/log` – Live serial/UART console
- `/lll/status` – JSON status endpoint (`present`, `scanActive`, `activeSpoolId`, `lastUart`)


## Hardware Credits & Modifications

### Custom Bridge PCB (`ExtSpool-RFID-Bridge_PCB_V2/`)
Custom KiCad PCB connecting the ESP32-C3 SuperMini, the NFC/RFID reader module, and the UART interface to the FLY-LLL Plus buffer. The directory includes the editable KiCad project files (`.kicad_pro`, `.kicad_sch`, `.kicad_pcb`).

### Filamentalist Classic Rewinder (`Filamentalist_Classic_Rewinder/`)
The mechanical rewinder parts in this folder are derived from the **[Filamentalist Classic Rewinder](https://github.com/Carrot-collective/Filamentalist_Rewinder)**, originally created by **SkiBikePrint** and the **Carrot Collective** (Enraged Rabbit Community), licensed under the **GNU General Public License v3.0 (GPLv3)**.

**Summary of modifications:**
- Adapted/added mounting points for the ESP32-C3 RFID reader module
- Adjusted clearances/brackets to integrate with the FLY-LLL Plus filament buffer

Both the modified STL files and the editable CAD source files (`LeftSupport_mod.stl` / `LeftSupport_mod.FCStd.step`) are included in this directory in compliance with GPLv3.


## License

Licensed under the **GNU General Public License v3.0 (GPLv3)**.

