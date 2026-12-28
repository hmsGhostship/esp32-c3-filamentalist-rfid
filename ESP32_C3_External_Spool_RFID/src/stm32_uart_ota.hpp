#pragma once
#include <Arduino.h>
#include <FS.h>

class Stm32UartOta {
 public:
  static constexpr uint32_t DEFAULT_BAUD = 115200;
  static constexpr uint16_t CHUNK_SIZE   = 256;
  static constexpr uint8_t  CMD_ACK      = 0x06;
  static constexpr uint8_t  CMD_NAK      = 0x15;
  static constexpr uint32_t MAX_FW_SIZE  = 53248UL; // 0x08003000 .. 0x0800FFFF

  // Variante A: Direkt aus einer Datei (z. B. LittleFS.open("/firmware.bin", "r"))
  static bool flashFromStream(HardwareSerial& serial,
                              Stream& fwStream,
                              uint32_t fwSize,
                              Stream* logOut = nullptr) {
    if (fwSize == 0 || fwSize > MAX_FW_SIZE) {
      if (logOut) logOut->printf("[OTA] Ungueltige Groesse: %lu Bytes\n", fwSize);
      return false;
    }

    // 1. Alte Empfangsbytes leeren
    while (serial.available() > 0) serial.read();

    // 2. Magic "OTA!" senden und auf "OK" warten
    if (logOut) logOut->println("[OTA] Sende OTA!-Trigger an Bootloader...");
    serial.write(reinterpret_cast<const uint8_t*>("OTA!"), 4);
    serial.flush();

    if (!waitForBytes(serial, "OK", 2, 1500)) {
      if (logOut) logOut->println("[OTA] Kein 'OK' vom Bootloader erhalten.");
      return false;
    }

    // 3. 4-Byte Firmware-Groesse (Little-Endian) senden
    uint8_t szBuf[4] = {
      static_cast<uint8_t>(fwSize & 0xFF),
      static_cast<uint8_t>((fwSize >> 8) & 0xFF),
      static_cast<uint8_t>((fwSize >> 16) & 0xFF),
      static_cast<uint8_t>((fwSize >> 24) & 0xFF)
    };
    serial.write(szBuf, 4);
    serial.flush();

    // Bootloader loescht jetzt die 2-KB-Pages -> etwas laengeres Timeout
    if (logOut) logOut->println("[OTA] Warte auf Flash-Erase-ACK...");
    if (!waitForAck(serial, 6000)) {
      if (logOut) logOut->println("[OTA] Erase fehlgeschlagen / NAK.");
      return false;
    }

    // 4. Chunks à 256 Bytes + 1 Byte XOR senden
    uint8_t chunk[CHUNK_SIZE];
    uint32_t sent = 0;

    while (sent < fwSize) {
      uint16_t toSend = (fwSize - sent > CHUNK_SIZE)
                            ? CHUNK_SIZE
                            : static_cast<uint16_t>(fwSize - sent);

      size_t got = fwStream.readBytes(chunk, toSend);
      if (got != toSend) {
        if (logOut) logOut->printf("[OTA] Lesefehler bei %lu/%lu\n", sent, fwSize);
        return false;
      }

      uint8_t xorVal = 0;
      for (uint16_t i = 0; i < toSend; ++i) xorVal ^= chunk[i];

      serial.write(chunk, toSend);
      serial.write(xorVal);
      serial.flush();

      if (!waitForAck(serial, 3000)) {
        if (logOut) logOut->printf("[OTA] Chunk-NAK/Timeout bei Offset %lu\n", sent);
        return false;
      }

      sent += toSend;
      if (logOut) {
        logOut->printf("[OTA] %lu / %lu Bytes (%.1f%%)\n",
                       sent, fwSize, (sent * 100.0f) / fwSize);
      }
    }

    if (logOut) logOut->println("[OTA] Fertig! STM32 startet neu in die neue App.");
    return true;
  }

  // Variante B: Komfort-Wrapper für LittleFS / SPIFFS
  static bool flashFromFile(HardwareSerial& serial,
                            fs::FS& fs,
                            const char* path,
                            Stream* logOut = nullptr) {
    File f = fs.open(path, "r");
    if (!f) {
      if (logOut) logOut->printf("[OTA] Datei nicht gefunden: %s\n", path);
      return false;
    }
    uint32_t sz = f.size();
    bool ok = flashFromStream(serial, f, sz, logOut);
    f.close();
    return ok;
  }

 private:
  static bool waitForAck(HardwareSerial& serial, uint32_t timeoutMs) {
    uint32_t start = millis();
    while ((millis() - start) < timeoutMs) {
      if (serial.available() > 0) {
        int b = serial.read();
        if (b == CMD_ACK) return true;
        if (b == CMD_NAK) return false;
      }
      delay(1);
    }
    return false;
  }

  static bool waitForBytes(HardwareSerial& serial,
                           const char* expected,
                           size_t len,
                           uint32_t timeoutMs) {
    size_t idx = 0;
    uint32_t start = millis();
    while ((millis() - start) < timeoutMs) {
      if (serial.available() > 0) {
        uint8_t b = static_cast<uint8_t>(serial.read());
        if (b == static_cast<uint8_t>(expected[idx])) {
          idx++;
          if (idx == len) return true;
        } else {
          idx = (b == static_cast<uint8_t>(expected[0])) ? 1 : 0;
        }
      }
      delay(1);
    }
    return false;
  }
};