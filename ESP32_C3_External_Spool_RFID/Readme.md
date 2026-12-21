
Bedienungsanleitung: Externer Spulenhalter-Scanner & FLY-LLL Plus Buffer

Diese Anleitung erklärt die gesamte Bedienung der Weboberfläche (http://k1c-ext.local bzw. IP-Adresse des ESP32-C3) inklusive der automatischen Spulenerkennung, der K1C-/Spoolman-Synchronisation sowie der drahtlosen Konfiguration und Firmware-Aktualisierung des FLY-LLL Plus Buffers.

1. Übersicht & Funktionsweise im Alltag

Der ESP32-C3 verbindet den PN532 NFC-Leser, den FLY-LLL Plus Buffer und deinen Creality K1C / Spoolman vollautomatisch miteinander:
1. Filament einlegen: Sobald du Filament in den FLY-LLL Plus einschiebst, erkennt der ESP32-C3 dies über den Hardware-Trigger (PA4 → GPIO3) und öffnet für 30 Sekunden das aktive NFC-Scan-Fenster (die Status-LED leuchtet blau-türkis).
2. Spule erkennen & synchronisieren: Hältst du die Creality-RFID-Spule an die PN532-Antenne (oder dreht sie beim Einzug daran vorbei), entschlüsselt der ESP32-C3 Material-ID, Farbe, Gewicht und Seriennummer. Die Status-LED wechselt auf die Spulenfarbe und die Daten werden automatisch an den K1C Material-Editor (Port 8088) gesendet – die Spule erscheint sofort im CFS-C Panel von Mainsail/Fluidd.
3. Filament entnehmen: Sobald das Filament aus dem FLY-LLL Plus herausgezogen wird (GPIO3 fällt auf LOW), wird die externe Spule auf dem K1C sofort geleert und in Spoolman wieder auf den Standort Regal zurückgesetzt.

2. Hauptansicht (Startseite)

Auf der Startseite der Weboberfläche siehst du den aktuellen Status der zuletzt gelesenen oder ausgewählten Spule:
• Brand / Material / Spool Size / Color: Zeigt Hersteller, Filamenttyp (inklusive 5-stelliger Material-ID), Restgewicht (falls mit Spoolman verknüpft) und Hex-Farbcode der aktuellen Spule an.
• Spoolman-Auswahl & Zuordnung: Über die Spoolman-Ansicht kannst du eine vorhandene Spule aus deiner Spoolman-Datenbank auswählen oder eine neu gescannte RFID-Spule direkt in Spoolman anlegen und dauerhaft mit ihrer Seriennummer verknüpfen.
• Manuelle Spulenvorgabe: Falls du eine Spule ohne RFID-Tag verwendest, kannst du Material, Gewicht und Farbe manuell auswählen und speichern.

3. Einstellungen (Zahnrad-Symbol / Konfigurationsmenü)

Über das Einstellungsmenü richtest du Netzwerk, Drucker-Anbindung und den FLY-LLL Plus ein:

Access Point (AP-Fallback)

• AP SSID & AP PASSWORD: Name und Passwort des eigenen WLAN-Hotspots (Standard: K1C_EXT_RFID / password), falls der ESP32-C3 dein Heimnetzwerk nicht erreichen kann (Fallback-IP: 10.1.0.1).

WiFi Connection (Heimnetzwerk)

• WIFI SSID & WIFI PASSWORD: Zugangsdaten deines heimischen WLANs.
• WIFI HOSTNAME: mDNS-Name, unter dem das Web-IF im Browser erreichbar ist (Standard: k1c-ext.local).

Printer (Creality K1C)

• PRINTER HOST/IP: IP-Adresse oder Hostname deines K1C (z. B. 192.168.178.58). Über Port 8088 werden erkannte Spulen direkt an das CFS-C Panel übermittelt.

Spoolman

• SPOOLMAN HOST/IP & PORT: IP-Adresse und Port deines Spoolman-Servers (Standardport: 7912). Ermöglicht Live-Abfrage der Restmenge (g) und automatische Standort-Aktualisierung.

FLY-LLL Plus Buffer

• Status: Zeigt live an, ob im FLY-LLL Plus aktuell Filament erkannt wird (Filament: EINGELEGT oder Filament: LEER) sowie die letzte UART-Meldung des Buffers.
• Button FLY-LLL Plus Konfigurator öffnen: Öffnet das vollständige Konfigurations- und Update-Fenster für den FLY-LLL Plus (siehe Abschnitt 4).
(Nach Änderungen in den Netzwerk-/Drucker-Feldern unten auf Save klicken – der ESP32-C3 speichert die Werte und startet neu.)

4. FLY-LLL Plus Configurator (WLAN-UART-Bridge)

In diesem Fenster konfigurierst und aktualisierst du den FLY-LLL Plus Buffer komplett drahtlos über WLAN (ohne USB-Kabel und ohne Abstecken des 24-V-Druckerkabels).

Obere Schnell-Buttons

• Read Current: Liest alle aktuell im Flash des FLY-LLL Plus gespeicherten Parameter über UART (115200 Baud) aus und trägt sie in die Felder ein.
• CFS-C + Y: Lädt bewährte Richtwerte für den Betrieb parallel zum CFS-C mit Y-Splitter (300 mm Y-Splitter, 450 mm Kollisionsschwelle, 1000 mm Gesamtlänge).
• Single Spool: Lädt Richtwerte für den direkten Betrieb ohne Y-Splitter (0 mm Y-Splitter, 0 mm Kollisionsschwelle, 1000 mm Gesamtlänge).

Parameter im Detail

• Speed (mm/s): Förder- und Rückzugsgeschwindigkeit des Stepper-Motors (5–150 mm/s, Standard: 55 mm/s).
• Y-Splitter (mm): Gemessene PTFE-Schlauchlänge vom internen Filamentsensor im FLY-LLL Plus bis zur Y-Weiche (0 setzen, wenn kein Y-Splitter verbaut ist).
• Collision (mm): Gemessene Strecke vom Filamentsensor bis ca. 150 mm hinter die Y-Weiche (noch vor dem Extruder). Tritt vor Erreichen dieser Strecke ein Widerstand auf, zieht der Buffer das Filament automatisch zurück (0 deaktiviert die Prüfung).
• Full Retract (mm): Gesamte PTFE-Schlauchlänge vom Filamentsensor des FLY-LLL Plus bis zu den Extruder-Zahnrädern am Druckkopf.
• Slip Comp (mm): Zusätzlicher Längenzuschlag zum Ausgleich von minimalem Förderschlupf (Standard: 20 mm).
• Ramp Offset (ms): Zeitkompensation für die Beschleunigungsrampe des Motors (Standard: 500 ms).
• Short Press (ms): Zeitgrenze für die Tasterbedienung am Buffer: Tastendrücke kürzer als dieser Wert starten den kontinuierlichen 1-Klick-Einzug/Rückzug; längere Tastendrücke stoppen beim Loslassen (Standard: 600 ms).
• Current (mA): RMS-Motorstrom des TMC2209-Treibers (200–1200 mA, Standard: 600 mA). Bei sehr langen PTFE-Schläuchen leicht erhöhen; bei weichem TPU reduzieren.
• Insert Mode:
	• 0 - Manual: Wartet nach dem Einschalten/Einschieben sicher auf einen 1-Klick-Startbefehl.
	• 1 - Auto: Startet den Einzug automatisch, sobald Filament eingeschoben wird.

Aktions-Buttons & Firmware-Update

• Save: Überträgt alle eingetragenen Werte per UART an den FLY-LLL Plus und speichert sie dauerhaft in dessen STM32-Flash.
• Defaults: Setzt den FLY-LLL Plus auf seine Werkseinstellungen zurück und liest die Werte neu ein.
• DFU Boot: Schaltet den FLY-LLL Plus manuell in den Bootloader-Modus.
• Select .bin → Flash LLL FW: Drahtloses Firmware-Update für den FLY-LLL Plus:
	1. Wähle über Select .bin die kompilierte firmware.bin (fly_buffer_f072c8) aus.
	2. Klicke auf Flash LLL FW und bestätige die Sicherheitsabfrage.
	3. Der ESP32-C3 versetzt den STM32 automatisch in den Bootloader, löscht den Flash, überträgt die neue Firmware per UART-Protokoll (AN3155) und startet den FLY-LLL Plus neu.
• Konsolenfenster (unten): Zeigt alle gesendeten Befehle (> ...), Antworten des FLY-LLL Plus (< ...) sowie den Status des Firmware-Uploads an.

5. System-Updates & Datenbank-Wartung (ESP32-C3)

Über die weiteren Dialoge im Einstellungsmenü verwaltest du den ESP32-C3 selbst:
• Firmware Updater (ESP32-C3): Ermöglicht das drahtlose OTA-Update der ESP32-C3-Firmware über eine .bin-Datei.
• Database Updater:
	• Update From Printer / Update From Spoolman: Synchronisiert die lokale Material-Datenbank (/idmap.txt) mit deinem K1C Material-Editor bzw. Spoolman.
	• Select file (material_database.json): Lädt eine eigene Materialdatenbank auf den ESP32-C3.
	• Reset Database: Setzt die Materialdatenbank auf den Auslieferungszustand zurück.