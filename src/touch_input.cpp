#include "touch_input.h"
#include "config.h"
#include <TFT_eSPI.h>
#include <SD.h>

extern TFT_eSPI tft;

namespace TouchInput {

namespace {
    // Touch laeuft ueber TFT_eSPI (TOUCH_CS in platformio.ini): Display und
    // Touch-Chip teilen sich beim Hosyond-Board denselben SPI-Bus.
    constexpr uint16_t Z_THRESHOLD = 350;

    constexpr int16_t MARGIN_PX = 24; // Abstand der Kalibrierungspunkte vom Rand

    // Rohe Min/Max-Werte aus der Kalibrierung. Bis zur ersten Kalibrierung
    // grosszuegige Standardwerte, damit die Kalibrierungs-Routine selbst schon
    // grob nutzbare (wenn auch ungenaue) Koordinaten bekommt.
    int16_t calXmin = 200;
    int16_t calXmax = 3900;
    int16_t calYmin = 200;
    int16_t calYmax = 3900;
    bool calibrationLoaded = false;

    bool lastTouched = false;
    Point lastRaw;

    // TEST DIAG - siehe touch_input.h::lastRawSample(). Rein additiv,
    // wird nur in rawPoint() unten passiv mitgeschrieben, beeinflusst
    // keinerlei bestehende Kalibrierungs-/Tap-Logik.
    RawSample lastRawSampleValue;

    // Siehe setRotated180() in touch_input.h - Default false (normale
    // Ausrichtung), wird beim Boot bzw. beim Umschalten im Menue gesetzt.
    bool rotated180 = false;

    // Zeitpunkt des letzten abgeschlossenen Taps (siehe wasTapped()/
    // msSinceLastTap()) - fuer den Menue-Inaktivitaets-Timeout.
    uint32_t lastTapMs = 0;

    int16_t clampi(int16_t v, int16_t lo, int16_t hi) {
        if (v < lo) return lo;
        if (v > hi) return hi;
        return v;
    }
}

void begin() {
    lastTapMs = millis();
}

void setRotated180(bool rotated) {
    rotated180 = rotated;
}

bool hasCalibration() { return calibrationLoaded; }

void setCalibration(int16_t rawXmin, int16_t rawXmax, int16_t rawYmin, int16_t rawYmax) {
    calXmin = rawXmin;
    calXmax = rawXmax;
    calYmin = rawYmin;
    calYmax = rawYmax;
    calibrationLoaded = true;
}

bool loadCalibration() {
    if (!SD.exists(Config::SD_CALIBRATION_FILE)) return false;

    File f = SD.open(Config::SD_CALIBRATION_FILE, FILE_READ);
    if (!f) return false;

    String line = f.readStringUntil('\n');
    f.close();
    line.trim();

    int p1 = line.indexOf(',');
    int p2 = line.indexOf(',', p1 + 1);
    int p3 = line.indexOf(',', p2 + 1);
    if (p1 < 0 || p2 < 0 || p3 < 0) return false;

    int16_t xmin = line.substring(0, p1).toInt();
    int16_t xmax = line.substring(p1 + 1, p2).toInt();
    int16_t ymin = line.substring(p2 + 1, p3).toInt();
    int16_t ymax = line.substring(p3 + 1).toInt();

    if (xmax <= xmin || ymax <= ymin) return false;

    setCalibration(xmin, xmax, ymin, ymax);
    return true;
}

void saveCalibration() {
    File f = SD.open(Config::SD_CALIBRATION_FILE, FILE_WRITE);
    if (!f) return;
    f.printf("%d,%d,%d,%d\n", calXmin, calXmax, calYmin, calYmax);
    f.close();
}

Point rawPoint() {
    Point p;
    uint16_t z = tft.getTouchRawZ();
    p.touched = (z > Z_THRESHOLD);
    if (p.touched) {
        uint16_t rx = 0, ry = 0;
        tft.getTouchRaw(&rx, &ry);
        // TEMP DEBUG (Hosyond bring-up): rohe Touch-Werte im Serial Monitor.
        static uint32_t lastDbgMs = 0;
        if (millis() - lastDbgMs > 150) {
            lastDbgMs = millis();
            Serial.printf("[touch] raw x=%u y=%u z=%u\n", rx, ry, z);
        }
        // Hosyond 4.0": Touch-Y laeuft gegenueber dem Display umgekehrt
        // (oben = hoher Rohwert) - hier spiegeln, damit alles Weitere
        // (Kalibrierung, Mapping) wie beim CYD funktioniert.
        ry = 4095 - ry;
        p.x = (int16_t)rx;
        p.y = (int16_t)ry;
        // TEST DIAG - siehe RawSample oben, rein passives Mitschreiben.
        lastRawSampleValue.x = (int16_t)rx;
        lastRawSampleValue.y = (int16_t)ry;
        lastRawSampleValue.z = (int16_t)z;
    }
    return p;
}

// TEST DIAG - siehe touch_input.h.
RawSample lastRawSample() {
    return lastRawSampleValue;
}

Point mappedPoint() {
    Point raw = rawPoint();
    Point out;
    out.touched = raw.touched;
    if (!raw.touched) return out;

    long mx = map((long)raw.x, calXmin, calXmax, MARGIN_PX, Config::SCREEN_WIDTH - MARGIN_PX);
    long my = map((long)raw.y, calYmin, calYmax, MARGIN_PX, Config::SCREEN_HEIGHT - MARGIN_PX);

    if (rotated180) {
        // Touch-Chip-Koordinaten sind an die physische Panel-Ausrichtung
        // gebunden, nicht an tft.setRotation() - bei gedrehtem Display muss
        // hier zusaetzlich gespiegelt werden, sonst zeigen Taps auf den
        // (visuell) verschobenen Buttons ins Leere.
        mx = (Config::SCREEN_WIDTH - 1) - mx;
        my = (Config::SCREEN_HEIGHT - 1) - my;
    }

    out.x = clampi((int16_t)mx, 0, Config::SCREEN_WIDTH - 1);
    out.y = clampi((int16_t)my, 0, Config::SCREEN_HEIGHT - 1);
    return out;
}

bool wasTapped(Point& outPoint) {
    Point cur = mappedPoint();

    bool fired = false;
    if (!cur.touched && lastTouched) {
        // Loslassen erkannt -> Tap an der zuletzt bekannten Position melden.
        outPoint = lastRaw;
        fired = true;
    }

    lastTouched = cur.touched;
    if (cur.touched) lastRaw = cur;

    if (fired) lastTapMs = millis();

    return fired;
}

uint32_t msSinceLastTap() {
    return millis() - lastTapMs;
}

}