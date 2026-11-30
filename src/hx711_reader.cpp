#include "hx711_reader.h"

HX711Reader::HX711Reader(uint8_t doutPin, uint8_t sckPin, uint8_t gain)
    : doutPin_(doutPin), sckPin_(sckPin), gain_(gain),
      offset_(0), scaleUnitsPerGram_(0.0f), calibrationSet_(false),
      lastRawReading_(0), hasLastRawReading_(false) {}

bool HX711Reader::begin() {
    hx711_.begin(doutPin_, sckPin_, gain_);

    // is_ready() HX711 butuh sedikit waktu setelah power-up sebelum
    // konversi pertama selesai (~sesuai clock internal chip, biasanya
    // <1 detik) -- tunggu sebentar dengan batas waktu supaya begin()
    // tidak hang selamanya kalau wiring salah/HX711 tidak terpasang.
    unsigned long start = millis();
    while (!hx711_.is_ready() && millis() - start < 2000) {
        delay(10);
    }

    if (!hx711_.is_ready()) {
        Serial.println("[HX711] TIDAK terdeteksi merespons -- cek wiring DOUT/SCK/VCC/GND.");
        return false;
    }

    Serial.println("[HX711] Terdeteksi & siap.");
    return true;
}

void HX711Reader::setCalibration(long offset, float scaleUnitsPerGram) {
    offset_ = offset;
    scaleUnitsPerGram_ = scaleUnitsPerGram;
    calibrationSet_ = (scaleUnitsPerGram_ != 0.0f);

    if (!calibrationSet_) {
        Serial.println("[HX711] PERINGATAN -- scale=0 diberikan, kalibrasi dianggap BELUM valid.");
    } else {
        Serial.printf("[HX711] Kalibrasi diset: offset=%ld scale=%.4f units/gram\n", offset_, scaleUnitsPerGram_);
    }
}

bool HX711Reader::isReady() {
    return hx711_.is_ready();
}

float HX711Reader::readWeightGrams() {
    if (!calibrationSet_) {
        // Tidak diam-diam mengembalikan angka mentah yang seolah-olah
        // gram -- itu bisa menyesatkan (kelihatan seperti data valid
        // padahal cuma raw ADC value). NAN memaksa caller sadar
        // kalibrasi belum diisi (sama filosofi dengan parseMyscaleWeight()
        // yang return NAN untuk data tidak lengkap).
        return NAN;
    }

    // read() pustaka menunggu DOUT tanpa batas -- HX711 mati = loop beku (hang 13 Okt?).
    if (!hx711_.wait_ready_timeout(200)) {
        return NAN;
    }
    long raw = hx711_.read();
    // BARU -- simpan raw SEBELUM konversi, expose lewat lastRawReading()
    // -- lihat catatan lengkap di hx711_reader.h. Ini BUKAN panggilan
    // HX711 tambahan, cuma menyimpan nilai yang SUDAH dihitung di
    // baris di atas (dulu dibuang begitu saja setelah dikonversi).
    lastRawReading_ = raw;
    hasLastRawReading_ = true;
    return (raw - offset_) / scaleUnitsPerGram_;
}

bool HX711Reader::readRawAverageSafe(uint8_t times, long& outAvg, unsigned long timeoutMs) {
    if (times == 0) return false;
    long long sum = 0;
    for (uint8_t i = 0; i < times; i++) {
        if (!hx711_.wait_ready_timeout(timeoutMs)) {
            return false;
        }
        sum += hx711_.read();
    }
    outAvg = (long)(sum / times);
    return true;
}

long HX711Reader::readRawAverage(uint8_t times) {
    // shortcut: gagal -> 0 (bukan hang); hanya dipakai jalur kosmetik/debug
    // (tare boot, Debug screen, serial 'raw'). Jalur yang butuh akurasi pakai readRawAverageSafe().
    long avg = 0;
    if (!readRawAverageSafe(times, avg, 500)) {
        Serial.println("[HX711] readRawAverage TIMEOUT -- HX711 tidak merespons, hasil 0.");
        return 0;
    }
    return avg;
}
