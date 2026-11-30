// ============================================================
// GBW FIRMWARE -- HARDWARE FINAL (GPIO motor + HX711 load cell + WiFi OTA)
// ============================================================
// Menggantikan Tasmota HTTP (WiFi kontrol) + Myscale (BLE) sepenuhnya
// di firmware ini -- kontrol grind murni GPIO + polling HX711, TIDAK
// bergantung WiFi/BLE sama sekali. Project TERPISAH dari firmware
// Tasmota+BLE (yang tetap dipertahankan utuh sebagai referensi/
// cadangan) -- lihat catatan migrasi di README.
//
// WiFi DITAMBAHKAN KEMBALI di firmware ini, TAPI HANYA untuk OTA
// update firmware (lihat ota_manager.h) -- SAMA SEKALI TIDAK dipakai
// untuk jalur kontrol grind. Motor & timbangan tetap berfungsi normal
// walau WiFi gagal connect atau sedang OTA. BLE TIDAK ada di firmware
// ini (dibahas terpisah nanti untuk remote monitoring/app companion,
// di luar scope saat ini).
//
// PERINGATAN KESELAMATAN -- BACA WIRING.md SEBELUM MENYAMBUNG APA PUN
// SECARA FISIK. Motor Eureka WAJIB dikontrol lewat relay module yang
// dipasang PARALEL dengan microswitch fisik (bukan sinyal 3.3V/5V
// langsung ke PCB kontrol seperti referensi upstream Specialita) --
// sisi kontak relay HARUS dianggap AC MAINS sampai diverifikasi
// sebaliknya. Lihat WIRING.md untuk detail & cara verifikasi.
//
// KALIBRASI HX711 WAJIB -- lihat README bagian "Cara kalibrasi
// HX711" sebelum HX711_CALIBRATION_OFFSET/SCALE di config.h diisi
// angka asli (placeholder 0 SENGAJA membuat readWeightGrams()
// menolak dipakai, lihat hx711_reader.h).
//
// ALGORITMA STOP: Early Stop G -- motor berhenti X gram sebelum
// target, sisa ditutup coast + post-purge + pulse correction.
// Settable dari Grind Parameters UI (0.5-10g, default 2.0g).
//
// Command Serial: 'grind <target_gram>' mulai grind, 'gs' status,
// 'stop' abort, 'raw' baca HX711 mentah.
//
// UI LVGL -- main.cpp adalah SATU-SATUNYA jembatan antara
// GrindController (business logic) dan g_ui_state (data UI) --
// lihat syncGrindControllerToUi()/handleGrindStateTransitionForUi()
// di bawah, dipanggil tiap loop() SETELAH grindController.update().
// Tombol Start di screen Idle memanggil grind_start() (extern
// function di file ini), tombol Stop di screen Predictive Grind/
// Pulse Correction memanggil
// grind_force_abort() (extern function baru, menggantikan TODO
// placeholder yang sebelumnya cuma navigate_to() tanpa hentikan
// motor -- lihat perubahan di screen_predictive_grind.cpp/
// screen_pulse_correction.cpp).
//
// build_src_filter di platformio.ini sudah diubah supaya src/ui/
// ikut dikompilasi -- LVGL + driver display/touch AMOLED (Arduino_GFX
// Arduino_CO5300 QSPI + FT6146 I2C touch, sesuai board
// ESP32-C6-Touch-AMOLED-1.64) ada di src/ui/lv_port.h/.cpp.
//
// SOAL PIN QSPI/I2C TOUCH: pin sudah diverifikasi dari source resmi
// vendor (clone github.com/waveshareteam/ESP32-C6-Touch-AMOLED-1.64,
// dua sumber independen -- contoh Arduino & BSP ESP-IDF -- sepakat
// pada angka yang sama; lihat komentar lengkap & tabel pin di
// src/ui/lv_port.h). Pin BELUM diverifikasi secara FISIK pada unit
// board yang benar-benar terpasang (mis. lewat multimeter/continuity
// test langsung ke board) -- verifikasi sejauh ini murni dari
// dokumen/source resmi vendor, bukan pengukuran fisik unit Anda
// sendiri. Compile akan tetap SUKSES walau ada perbedaan revisi
// board yang tidak terduga -- kesalahan baru kelihatan saat uji fisik
// (display/touch tidak berfungsi). Tetap ikuti langkah uji bertahap
// di WIRING.md/README (nyalakan display dulu tanpa motor/HX711
// tersambung ke listrik mains) sebelum menganggap semua pin benar.
// ============================================================

#include <Arduino.h>
#include <esp_system.h>  // esp_reset_reason() -- BARU, diagnostik reset-reason (lihat catatan lengkap di debug_snapshot.h/s_resetReasonStr di bawah). API dikonfirmasi dipakai persis sama di reference project jaapp/smart-grind-by-weight (src/main.cpp), bukan tebakan.
#include <Preferences.h>  // BARU -- persist 4 setting UI (Tolerance/Max Pulses/Settle Time/Coast Ratio) lintas restart, disepakati eksplisit setelah kejadian Settle Time 700ms hilang gara-gara restart. Wrapper NVS bawaan Arduino-ESP32 core, TIDAK perlu tambah dependency baru. Partition scheme (min_spiffs.csv) SUDAH punya partisi nvs bawaan (0x5000 = 20KB) -- lebih dari cukup untuk 4 nilai kecil ini, TIDAK perlu ubah skema partisi.
#include "config.h"
#include "weight_filter.h"
#include "motor_controller.h"
#include "hx711_reader.h"
#include "grind_controller.h"
#include "debug_snapshot.h"
#include "ota_manager.h"
#include "web_monitor.h"
#include "diag_trace.h"

// ============================================================
// UI LVGL -- WIRING GrindController <-> g_ui_state (lihat brief
// section 5 poin 1-6). ui/ SEKARANG di-include ke build (lihat
// platformio.ini, baris exclude -<ui/> sudah dihapus).
//
// main.cpp TETAP satu-satunya "otak" yang tahu tentang
// GrindController -- ui_*.cpp TIDAK PERNAH include grind_controller.h
// langsung (dependency arahnya SATU ARAH: GrindController -> main.cpp
// -> g_ui_state -> UI, bukan sebaliknya). Ini menjaga UI murni
// presentation layer, sesuai catatan arsitektur di ui_common.h.
// ============================================================
#include "ui/ui_common.h"
#include "ui/lv_port.h"

extern void ui_init(void);
extern void ui_tick(void);
extern void ui_transition_to_pulse_correction(void);
extern void ui_transition_to_done(void);
extern ui_screen_id_t ui_get_current_screen(void);  // BARU -- lihat catatan bug di ui_screen_manager.cpp dan handleGrindStateTransitionForUi() di bawah
extern unsigned long ui_home_gesture_count(void);  // BARU -- diagnostik lompat-ke-Set-Target, lihat debug_snapshot.h
extern unsigned long lv_port_touch_recovery_count(void);  // BARU -- diagnostik sama, lihat lv_port.h

static WeightFilter weightFilter;
static GpioMotorController motorController(MOTOR_GPIO_PIN, MOTOR_GPIO_ACTIVE_HIGH);
static HX711Reader hx711(HX711_DOUT_PIN, HX711_SCK_PIN, HX711_GAIN);
static GrindController grindController(&weightFilter, &motorController);
static OtaManager otaManager;

// Dipakai untuk deteksi PERUBAHAN state (edge-triggered) supaya
// ui_transition_to_pulse_correction()/ui_transition_to_done() cuma
// dipanggil SEKALI per transisi, bukan tiap loop selama state itu
// aktif (navigate_to() di ui_screen_manager.cpp memicu animasi fade
// tiap dipanggil -- kalau dipanggil berulang tiap loop, animasi akan
// retrigger terus dan screen jadi tidak bisa dipakai/di-tap).
static GrindState s_lastGrindState = GrindState::IDLE;

// ------------------------------------------------------------
// Reset-reason SAAT BOOT -- BARU, ditambahkan untuk diagnosis laporan
// "layar tiba-tiba lompat ke Set Target SAAT GRINDING, sesekali/
// random, kedipan lebih cepat dari reboot penuh". Dibaca SEKALI di
// setup() (lihat pemanggilan esp_reset_reason() di sana), disimpan ke
// string statis ini supaya Debug screen bisa menampilkannya kapan
// saja tanpa perlu Serial -- reset-reason TETAP bertahan sampai
// reboot BERIKUTNYA, jadi walau kedipan layar terasa cepat (bukan
// reboot penuh yg lambat), field ini tetap berguna sebagai bukti
// PENYINGKIR kalau reboot BUKAN penyebabnya (mis. kalau setelah
// kejadian ternyata reason masih "POWERON" dari boot pertama, itu
// artinya TIDAK ADA reboot baru terjadi -- penyebab kejadian ada di
// tempat lain, lihat s_homeGestureCount/touch recovery counter).
// Pola case switch DISALIN dari referensi upstream jaapp/
// smart-grind-by-weight (src/main.cpp) -- API esp_reset_reason_t
// dikonfirmasi dipakai sama persis di sana, bukan tebakan.
static const char* s_resetReasonStr = "UNKNOWN";

// RIWAYAT SINGKAT "Berat (gram)" di Debug screen (3 iterasi
// perbaikan, disederhanakan di sini supaya tidak berulang-ulang di
// tiap titik pemakaian -- lihat grind_get_debug_snapshot() untuk
// implementasi AKTIF sekarang):
//   1. AWALNYA: baca hx711.readWeightGrams() langsung dari Debug
//      screen -- SELALU NAN (rebutan siklus ready HX711 dengan
//      loop()).
//   2. FIX #1: pakai weightFilter.latestWeight() (cache hasil loop()
//      yang SUDAH lolos filter outlier) -- benar untuk keperluan
//      grind, TAPI tidak berguna sebagai timbangan biasa (taruh
//      benda mendadak = lonjakan besar = DITOLAK filter outlier yang
//      dirancang untuk flow kopi halus, lihat weight_filter.cpp).
//   3. FIX #2 (SEKARANG AKTIF): "Berat (gram)" dihitung MANUAL dari
//      snap.rawAdc (raw ADC, SUDAH dihitung terpisah di
//      grind_get_debug_snapshot(), TIDAK ADA panggilan HX711
//      tambahan) dikurangi s_debugTareOffset (tare KHUSUS Debug, lihat
//      debugScaleTare() di bawah), dibagi hx711.currentScale().
//      BUKAN LAGI lewat weightFilter (filter outlier) SAMA SEKALI --
//      field ini sekarang timbangan biasa, auto-tare tiap masuk Debug,
//      TIDAK mempengaruhi logic grind (yang tetap pakai weightFilter
//      via jalur terpisah).

// BARU -- offset tare KHUSUS mode timbangan Debug screen, disepakati
// eksplisit: "masuk menu Debug -> auto-tare -> taruh benda -> muncul
// berat bersihnya". TERPISAH TOTAL dari hx711.offset_ (offset
// kalibrasi grind) -- SENGAJA TIDAK pakai hx711.setCalibration() di
// sini, supaya tare Debug TIDAK PERNAH mengubah/mengacaukan offset
// yang dipakai grind (grind_start() auto-tare-nya sendiri, terpisah,
// TETAP seperti semula, tidak disentuh perubahan ini). Field
// "Berat (gram)" di Debug dihitung MANUAL dari
// (raw_ADC_sekarang - s_debugTareOffset) / hx711.currentScale(),
// BUKAN lewat HX711Reader::readWeightGrams() yang pakai offset_
// globalnya sendiri.
static long s_debugTareOffset = 0;
static bool s_hasDebugTare = false;

// Dipanggil dari ui_open_debug() (ui_screen_manager.cpp) SETIAP KALI
// operator masuk Debug screen (BUKAN cuma sekali sejak boot -- lihat
// catatan get_or_create_screen()/cache layar, ui_screen_manager.cpp:
// create() cuma jalan sekali, TAPI navigate_to()/ui_open_debug()
// jalan TIAP KALI). BLOCKING sesaat (readRawAverage(10), ~1 detik di
// siklus 10Hz) -- pola SAMA seperti auto-tare grind_start(), DITERIMA
// karena dipanggil SEKALI per kunjungan Debug, bukan di loop() rutin.
void debugScaleTare() {
    s_debugTareOffset = hx711.readRawAverage(10);
    s_hasDebugTare = true;
}

// Preferences object untuk NVS namespace "gbw" -- DIPINDAH ke sini
// (SEBELUMNYA dideklarasikan lebih jauh di bawah, dekat
// loadSettingsFromNVS()) supaya calibWizardSave() di blok wizard
// kalibrasi tepat di bawah ini bisa memakainya (C++ butuh deklarasi
// SEBELUM pemakaian pertama). loadSettingsFromNVS()/saveSettingsToNVS()
// di bawah TETAP memakai variabel global yang SAMA ini, tidak ada
// deklarasi duplikat.
static Preferences settingsPrefs;

// ============================================================
// CHECKPOINT DIAGNOSTIK NVS -- tulis label titik eksekusi ke flash
// (namespace "gbwdiag", terpisah dari "gbw" settings) agar bisa
// dibaca SETELAH reboot/freeze tanpa perlu Serial/USB. Berguna untuk
// mengetahui di mana persis firmware berhenti sebelum reboot POWERON
// yang terjadi di tengah sesi grind (tidak bisa diketahui dari
// Debug screen karena counter-nya RAM-only dan ter-reset saat boot).
//
// saveCheckpoint() sengaja dibuat SESIMPEL mungkin -- Preferences
// begin()/end() tiap panggilan (bukan biarkan terbuka) supaya:
// (a) data pasti ter-flush ke flash, tidak cuma di buffer (Preferences
//     Arduino di ESP32 sudah menggunakan NVS yang di-commit tiap
//     putString(), tapi begin(false)/end() eksplisit menghilangkan
//     ambiguitas), (b) aman dipanggil dari mana saja tanpa state
//     "apakah Preferences sedang terbuka?" -- tidak ada shared state
//     antara saveCheckpoint() dan settingsPrefs/diagPrefs lain.
//
// LABEL -- maksimal 14 karakter (batas aman NVS key + overhead), pola
// <konteks>_<tahap>. Daftar lengkap: lihat titik-titik pemanggilan
// di grind_controller.cpp dan grind_start() di main.cpp di bawah.
//
// MEMBACA CHECKPOINT: lewat Debug screen -> field "Last checkpoint"
// yang ditambahkan ke DebugSnapshot dan screen_debug.cpp.
// ============================================================
static Preferences diagPrefs;

// Checkpoint RAM -- selalu diupdate, tampil di Debug screen real-time.
// Tidak survive reboot.
static char   s_lastCpRam[16]  = "(belum ada)";
static unsigned long s_lastCpRamMs = 0;

// Label yang wajib flush ke NVS (survive reboot untuk diagnostik):
// - grind_start     : awal sesi
// - flow_confirmed  : flow terdeteksi, model aktif
// - motor_stop      : predictive stop terjadi
// - purge_motor_on  : motor purge nyala (motor aktif lagi setelah stop)
// - done_success    : grind selesai akurat
// - done_inaccurate : grind selesai tidak akurat
// - abort_r*        : grind dibatalkan
// Semua label lain hanya RAM -- mengurangi flash write dari ~35x
// menjadi ~4-6x per grind untuk menghindari NVS write berlebihan
// yang berpotensi menyebabkan blocking, flash wear, dan state
// tidak konsisten bila terjadi reset/power loss saat write.
static bool isNvsCheckpoint(const char* label) {
    if (strncmp(label, "grind_start",    11) == 0) return true;
    if (strncmp(label, "flow_confirmed", 14) == 0) return true;
    if (strncmp(label, "motor_stop",     10) == 0) return true;
    if (strncmp(label, "purge_motor_on", 14) == 0) return true;
    if (strncmp(label, "done_success",   12) == 0) return true;
    if (strncmp(label, "done_inaccurate",15) == 0) return true;
    if (strncmp(label, "abort_r",         7) == 0) return true;
    if (strncmp(label, "cmp_",           4) == 0) return true;  // jalur penyelesaian (diagnosa hang)
    if (strncmp(label, "pulse_motor_on", 14) == 0) return true;  // v2.2: fase fine tuning (hanya 2 titik, hemat flash)
    if (strncmp(label, "pulse_eval",     10) == 0) return true;
    if (strncmp(label, "lvgl_assert",    11) == 0) return true;  // v2.2: assert LVGL (heap/NULL)
    return false;
}

void saveCheckpoint(const char* label) {
    unsigned long nowMs = millis();

    // Selalu simpan ke RAM
    strncpy(s_lastCpRam, label, sizeof(s_lastCpRam) - 1);
    s_lastCpRam[sizeof(s_lastCpRam) - 1] = '\0';
    s_lastCpRamMs = nowMs;

    // Hanya flush ke NVS untuk checkpoint penting
    if (isNvsCheckpoint(label)) {
        diagPrefs.begin("gbwdiag", false);
        diagPrefs.putString("last_cp", label);
        diagPrefs.putULong("last_cp_ms", nowMs);
        diagPrefs.end();
    }
}

// v2.2 -- dipanggil LV_ASSERT_HANDLER (lv_conf.h). Sebelumnya `while(1)` = alat beku
// tanpa jejak. Sekarang: catat ke NVS (dibaca lewat /status `last_cp`), motor dipastikan
// tidak dipegang oleh LVGL, lalu restart.
extern "C" void lvgl_assert_fail(void) {
    saveCheckpoint("lvgl_assert");
    delay(50);
    esp_restart();
}


// screen_calibration_wizard.cpp (UI_SCREEN_CALIBRATION_WIZARD).
// Menggantikan proses "kirim data ke Claude, hitung manual, edit
// config.h, compile, OTA" yang sebelumnya perlu tiap kali scale HX711
// drift -- sekarang operator bisa kalibrasi ulang langsung dari layar,
// tersimpan ke NVS, TIDAK perlu compile ulang.
//
// ALUR (disepakati eksplisit dengan Wahyu):
//   1. calibWizardTareEmpty()  -- timbangan kosong, baca offset baru
//   2. calibWizardReadPoint()  -- beban 1 taruh, baca raw ADC
//   3. calibWizardReadPoint()  -- beban 2 (beda dari beban 1), baca raw ADC
//   4. calibWizardComputeScale() -- hitung scale baru dari 2 titik,
//      DAN residual di kedua titik itu (LINEAR FIT LEWAT OFFSET DARI
//      LANGKAH 1, BUKAN least-squares 2 variabel -- offset dari tare
//      kosong dianggap PASTI benar, cuma scale yang dicari, konsisten
//      dengan cara HX711_CALIBRATION_OFFSET/SCALE dipisah di seluruh
//      firmware ini)
//   5. Operator lihat hasil (scale lama vs baru + residual) -> SIMPAN
//      (calibWizardSave()) atau BATAL (buang, tidak sentuh NVS/scale
//      aktif sama sekali)
//
// Semua raw ADC dibaca BLOCKING (readRawAverage(10), ~1 detik per
// panggilan) -- DITERIMA, wizard ini aksi eksplisit operator, bukan
// bagian dari loop() rutin, pola sama seperti debugScaleTare().
// ============================================================
static long s_calibOffset = 0;
static long s_calibRaw1 = 0;
static long s_calibRaw2 = 0;
static float s_calibWeight1 = 0.0f;
static float s_calibWeight2 = 0.0f;
static float s_calibScaleOld = 0.0f;
static float s_calibScaleNew = 0.0f;
static float s_calibResidual1 = 0.0f;
static float s_calibResidual2 = 0.0f;

// true kalau salah satu bacaan wizard timeout -- ComputeScale lalu menolak
// hasilnya supaya kalibrasi dari angka 0/rusak tidak pernah tersimpan.
static bool s_calibReadFailed = false;

void calibWizardTareEmpty() {
    s_calibReadFailed = !hx711.readRawAverageSafe(10, s_calibOffset, 500);
}

// point: 1 atau 2. weightGrams: berat aktual yang operator masukkan
// lewat keypad (screen_calibration_wizard.cpp).
void calibWizardReadPoint(int point, float weightGrams) {
    long raw = 0;
    if (!hx711.readRawAverageSafe(10, raw, 500)) s_calibReadFailed = true;
    if (point == 1) {
        s_calibRaw1 = raw;
        s_calibWeight1 = weightGrams;
    } else {
        s_calibRaw2 = raw;
        s_calibWeight2 = weightGrams;
    }
}

// Dipanggil SETELAH kedua titik terbaca. Hitung scale baru dari
// SATU titik yang beratnya lebih besar (lebih sedikit relative error
// dari noise HX711 dibanding titik kecil), lalu titik lain dipakai
// MURNI untuk verifikasi (residual) -- BUKAN dirata-ratakan dengan
// titik pertama, supaya konsisten dengan hasil kalkulasi manual
// sebelumnya (lihat riwayat HX711_CALIBRATION_SCALE di config.h: 3
// sampel manual sebelumnya juga diverifikasi begini, BUKAN
// least-squares 2 variabel).
//
// Return false kalau kedua berat yang dimasukkan operator sama/terlalu
// dekat (pembagi mendekati nol, hasil scale tidak bisa dipercaya) --
// caller (screen_calibration_wizard.cpp) HARUS cek return value ini
// sebelum menampilkan hasil, tampilkan pesan error alih-alih angka
// yang tidak masuk akal.
bool calibWizardComputeScale() {
    if (s_calibReadFailed) return false;  // HX711 timeout di salah satu bacaan
    // Pilih titik dengan berat LEBIH BESAR sebagai basis kalkulasi
    // scale (relative error dari noise HX711 lebih kecil di berat
    // besar -- sama alasan seperti kenapa brief kalibrasi awal pakai
    // beban 21-452g, bukan cuma beban kecil <20g).
    long rawBasis, rawOther;
    float weightBasis, weightOther;
    if (fabsf(s_calibWeight1) >= fabsf(s_calibWeight2)) {
        rawBasis = s_calibRaw1; weightBasis = s_calibWeight1;
        rawOther = s_calibRaw2; weightOther = s_calibWeight2;
    } else {
        rawBasis = s_calibRaw2; weightBasis = s_calibWeight2;
        rawOther = s_calibRaw1; weightOther = s_calibWeight1;
    }

    if (weightBasis < 1.0f) return false;  // berat basis terlalu kecil/nol, tidak valid

    s_calibScaleOld = hx711.currentScale();  // scale AKTIF sekarang (bisa dari NVS kalibrasi sebelumnya, BUKAN selalu config.h default)
    s_calibScaleNew = (float)(rawBasis - s_calibOffset) / weightBasis;
    if (s_calibScaleNew <= 0.0f || isnan(s_calibScaleNew)) return false;

    // Residual -- prediksi berat di TIAP titik pakai scale baru,
    // dibandingkan berat yang operator masukkan. Residual titik basis
    // seharusnya ~0 (dipakai untuk hitung scale itu sendiri); residual
    // titik lain adalah VERIFIKASI LINEARITAS SEBENARNYA.
    float predictedBasis = (float)(rawBasis - s_calibOffset) / s_calibScaleNew;
    float predictedOther = (float)(rawOther - s_calibOffset) / s_calibScaleNew;
    float residBasis = predictedBasis - weightBasis;
    float residOther = predictedOther - weightOther;

    // Simpan residual sesuai urutan point 1/2 ASLI (bukan basis/other)
    // supaya screen_calibration_wizard.cpp bisa tampilkan "Beban 1: ...g,
    // Beban 2: ...g" konsisten dengan urutan yang operator lihat saat
    // memasukkan berat.
    if (fabsf(s_calibWeight1) >= fabsf(s_calibWeight2)) {
        s_calibResidual1 = residBasis;
        s_calibResidual2 = residOther;
    } else {
        s_calibResidual1 = residOther;
        s_calibResidual2 = residBasis;
    }

    return true;
}

float calibWizardScaleOld() { return s_calibScaleOld; }
float calibWizardScaleNew() { return s_calibScaleNew; }
float calibWizardResidual1() { return s_calibResidual1; }
float calibWizardResidual2() { return s_calibResidual2; }

// Tulis scale baru ke NVS (namespace "gbw", SAMA seperti 5 setting
// lain -- lihat loadSettingsFromNvs()/saveSettingsToNvs() di bawah)
// DAN langsung aktifkan runtime lewat hx711.setCalibration() (offset
// TETAP dari auto-tare grind_start() seperti biasa -- TIDAK disentuh
// di sini, HANYA scale yang berubah).
void calibWizardSave() {
    settingsPrefs.begin("gbw", false);
    settingsPrefs.putFloat("hx_scale", s_calibScaleNew);
    settingsPrefs.end();

    hx711.setCalibration(hx711.currentOffset(), s_calibScaleNew);
    Serial.printf("[CALIB] Scale HX711 baru disimpan ke NVS & diaktifkan: %.4f (lama: %.4f)\n",
                  s_calibScaleNew, s_calibScaleOld);
}

static void captureResetReason() {
    esp_reset_reason_t rr = esp_reset_reason();
    switch (rr) {
        case ESP_RST_POWERON:   s_resetReasonStr = "POWERON"; break;
        case ESP_RST_EXT:       s_resetReasonStr = "EXT (Reset Pin)"; break;
        case ESP_RST_SW:        s_resetReasonStr = "SW (esp_restart)"; break;
        case ESP_RST_PANIC:     s_resetReasonStr = "PANIC (Exception)"; break;
        case ESP_RST_INT_WDT:   s_resetReasonStr = "INT_WDT"; break;
        case ESP_RST_TASK_WDT:  s_resetReasonStr = "TASK_WDT"; break;
        case ESP_RST_WDT:       s_resetReasonStr = "WDT"; break;
        case ESP_RST_DEEPSLEEP: s_resetReasonStr = "DEEPSLEEP"; break;
        case ESP_RST_BROWNOUT:  s_resetReasonStr = "BROWNOUT"; break;
        case ESP_RST_SDIO:      s_resetReasonStr = "SDIO"; break;
        default:                s_resetReasonStr = "UNKNOWN"; break;
    }
    Serial.printf("[BOOT] Reset reason: %s (%d)\n", s_resetReasonStr, (int)rr);
}

// ------------------------------------------------------------
// Persist 4 setting UI (Tolerance/Max Pulses/Settle Time/Coast Ratio)
// ke NVS lewat Preferences -- BARU, disepakati eksplisit setelah
// kejadian nyata: Settle Time diset 700ms lewat UI, hilang begitu
// board restart (baik disengaja maupun akibat bug lompat-ke-Set-
// Target yang kadang memicu reboot tak terduga -- lihat catatan
// s_resetReasonStr di atas). SEBELUM ini, g_ui_state HANYA in-memory
// runtime (lihat TODO lama di save_cb(), screen_settings.cpp).
//
// Namespace "gbw" (bukan default kosong) -- max 15 karakter per
// Preferences API, sengaja pendek & spesifik supaya tidak bentrok
// kalau kelak ada namespace NVS lain (mis. WiFi credentials).
// Key JUGA max 15 karakter -- "tol_g"/"max_pulse"/"settle_ms"/
// "coast_ratio" semua di bawah batas itu. (Deklarasi objek
// settingsPrefs SENDIRI ada lebih awal di file ini, dekat
// debugScaleTare() -- lihat catatan di sana.)

// Dipanggil SEKALI di setup(), SEBELUM apa pun yang membaca
// g_ui_state.accuracy_tolerance_g/max_pulse_attempts/settle_time_ms/
// coast_ratio (mis. syncUiSettingsToGrindController() pertama kali).
// Kalau NVS belum pernah ditulis (board baru pertama kali pakai
// fitur ini, atau namespace "gbw" belum ada), getFloat()/getInt()/
// getULong() otomatis mengembalikan defaultValue yang diberikan --
// dalam kasus ini, nilai config.h yang SAMA seperti yang SUDAH dipakai
// g_ui_state saat ini (lihat designated initializer di
// ui_screen_manager.cpp) -- jadi behavior lama TIDAK BERUBAH untuk
// board yang belum pernah menekan tombol Save lewat firmware versi
// ini.
static void loadSettingsFromNVS() {
    // true = read-only mode -- SENGAJA, load TIDAK PERNAH perlu
    // menulis, membuka read-write tanpa keperluan menulis berisiko
    // (walau kecil) korupsi entri kalau power hilang di tengah
    // operasi baca yang salah dibuka mode tulis.
    settingsPrefs.begin("gbw", true);
    g_ui_state.accuracy_tolerance_g = settingsPrefs.getFloat("tol_g", GRIND_ACCURACY_TOLERANCE_G);
    g_ui_state.max_pulse_attempts = settingsPrefs.getInt("max_pulse", GRIND_MAX_PULSE_ATTEMPTS);
    g_ui_state.settle_time_ms = settingsPrefs.getULong("settle_ms", GRIND_SCALE_PRECISION_SETTLING_TIME_MS);
    {
        float esg = settingsPrefs.getFloat("early_stop_g", 2.0f);
        if (!isfinite(esg) || esg < 0.5f || esg > 10.0f) esg = 2.0f;
        g_ui_state.early_stop_g = esg;
    }
    g_ui_state.post_purge_enabled = settingsPrefs.getBool("purge_en", false);
    g_ui_state.post_purge_pulse_count = settingsPrefs.getInt("purge_cnt", GRIND_POST_PURGE_PULSE_COUNT_DEFAULT);
    g_ui_state.stability_threshold_g = settingsPrefs.getFloat("stab_thresh", 0.3f);
    settingsPrefs.end();
    Serial.printf("[NVS] Settings dimuat -- tolerance=%.3fg max_pulses=%d settle=%lums early_stop=%.2fg post_purge=%s(%d)\n",
                  g_ui_state.accuracy_tolerance_g, g_ui_state.max_pulse_attempts,
                  g_ui_state.settle_time_ms, g_ui_state.early_stop_g,
                  g_ui_state.post_purge_enabled ? "ON" : "OFF", g_ui_state.post_purge_pulse_count);
}

// Dipanggil dari save_cb() (screen_settings.cpp) SAAT TOMBOL SAVE
// DITEKAN SAJA -- BUKAN tiap kali stepper +/- ditekan. NVS/flash
// punya batas siklus tulis (wear leveling built-in Espressif
// membantu, tapi tetap bukan alasan menulis berlebihan) -- long-press
// stepper bisa memicu puluhan event LV_EVENT_LONG_PRESSED_REPEAT per
// detik, menulis NVS di situ akan sia-sia dan berisiko mempercepat
// keausan flash tanpa manfaat (operator belum tentu selesai
// menentukan angka akhirnya).
extern void saveSettingsToNVS() {
    // false = read-write mode -- perlu untuk menulis.
    settingsPrefs.begin("gbw", false);
    settingsPrefs.putFloat("tol_g", g_ui_state.accuracy_tolerance_g);
    settingsPrefs.putInt("max_pulse", g_ui_state.max_pulse_attempts);
    settingsPrefs.putULong("settle_ms", g_ui_state.settle_time_ms);
    settingsPrefs.putFloat("early_stop_g", g_ui_state.early_stop_g);
    settingsPrefs.putBool("purge_en", g_ui_state.post_purge_enabled);
    settingsPrefs.putInt("purge_cnt", g_ui_state.post_purge_pulse_count);
    settingsPrefs.putFloat("stab_thresh", g_ui_state.stability_threshold_g);
    settingsPrefs.end();
    Serial.printf("[NVS] Settings disimpan -- tolerance=%.3fg max_pulses=%d settle=%lums early_stop=%.2fg post_purge=%s(%d)\n",
                  g_ui_state.accuracy_tolerance_g, g_ui_state.max_pulse_attempts,
                  g_ui_state.settle_time_ms, g_ui_state.early_stop_g,
                  g_ui_state.post_purge_enabled ? "ON" : "OFF", g_ui_state.post_purge_pulse_count);
}

// ------------------------------------------------------------
// Dipanggil ui_screen_manager.cpp (tombol Start di screen Idle) --
// nama function DIPERTAHANKAN "grind_start" sesuai komentar lama di
// ui_screen_manager.cpp/README (lihat catatan kompatibilitas nama).
//
// RETURN VALUE ditambahkan (bool, sebelumnya void) -- BUG DITEMUKAN
// LEWAT TESTING SISTEMATIS (skenario: board standalone tanpa HX711,
// tombol Start ditekan -> startGrind() DITOLAK & GrindController
// balik ke IDLE, TAPI UI sudah kadung navigasi ke screen Predictive
// Grind sebelum tahu hasilnya -- lihat ui_start_grind() di
// ui_screen_manager.cpp). Tanpa return value ini, caller (UI) tidak
// pernah tahu startGrind() gagal, sehingga layar "Detecting Flow"
// nyangkut selamanya: GrindController sudah IDLE, forceAbort() dari
// tombol Stop jadi early-return tanpa efek (lihat guard di
// GrindController::forceAbort()), padahal secara visual UI masih di
// screen Predictive Grind.
// ------------------------------------------------------------
static bool s_tareFailed = false;  // true kalau grind_start() terakhir ditolak karena auto-tare timeout

bool grind_start(float target_g) {
    s_tareFailed = false;
    // AUTO-TARE -- dijalankan SEKALI di sini, SEBELUM startGrind()
    // sama sekali menyentuh weightFilter_/hasSample()/computeFlowRate().
    // Alasan (disepakati dengan Wahyu setelah kalibrasi fisik HX711):
    // raw baseline (offset nol) HX711 terbukti drift signifikan (>900
    // unit raw antar sesi, setara ~0.45g pada HX711_CALIBRATION_SCALE
    // hasil kalibrasi -- 4.5x tolerance minimum 0.1g) bahkan setelah
    // device menyala 1 jam tanpa disentuh. HX711_CALIBRATION_SCALE
    // (slope gram-per-unit) diyakini stabil jangka panjang dan TETAP
    // dari config.h -- HANYA offset yang perlu segar tiap sesi.
    //
    // "Fresh" di sini artinya: berapa pun berat yang ada di load cell
    // SAAT TOMBOL START DITEKAN (portafilter/dosing cup kosong sudah
    // boleh terpasang) DIANGGAP NOL. Ini SENGAJA menggantikan makna
    // startWeightG_ sebagai "baseline gram sebelum grind" -- setelah
    // auto-tare ini, weightFilter_->latestWeight() akan mulai dari
    // ~0 dengan sendirinya, startGrind() TIDAK diubah sama sekali.
    //
    // BLOCKING sesaat (readRawAverage(10), pola sama seperti command
    // Serial 'raw') -- durasi sama seperti perintah 'raw' yang sudah
    // dipakai rutin tanpa masalah, jadi diterima di titik SEBELUM
    // grind dimulai (bukan di tengah grind/loop() rutin).
    // PENTING: pakai hx711.currentScale() (scale AKTIF saat ini), BUKAN
    // HX711_CALIBRATION_SCALE (compile-time) langsung -- kalau operator
    // sudah pakai wizard kalibrasi (calibWizardSave(), tersimpan NVS),
    // currentScale() sudah berisi nilai NVS itu sejak setup(). Memakai
    // define compile-time di sini akan DIAM-DIAM MENIMPA BALIK scale
    // wizard ke nilai config.h lama SETIAP KALI grind dimulai -- bug
    // yang HARUS dihindari (ditemukan saat menambahkan wizard
    // kalibrasi, sebelum sempat jadi masalah nyata).
    float activeCalibScale = hx711.currentScale();
    if (activeCalibScale != 0.0f) {
        long freshOffset = 0;
        if (!hx711.readRawAverageSafe(10, freshOffset, 500)) {
            Serial.println("[HX711] Auto-tare GAGAL -- HX711 tidak merespons (timeout). Grind ditolak.");
            s_tareFailed = true;
            return false;
        }
        hx711.setCalibration(freshOffset, activeCalibScale);
        // WAJIB reset weightFilter SETELAH offset baru diset -- lihat
        // catatan lengkap di WeightFilter::reset() (weight_filter.h).
        // Tanpa ini, sample lama (basis offset SEBELUM tare) masih
        // ada di buffer/lastWeight_, dan sample pertama pasca-tare
        // bisa ditolak sebagai "delta absurd" oleh pushRawSample().
        weightFilter.reset();

        // BUG DITEMUKAN & DIPERBAIKI (lewat layar Debug baru + testing
        // fisik langsung bareng Wahyu): weightFilter.reset() di atas
        // membuat hasLastSample_ langsung false, TAPI startGrind() di
        // bawah dipanggil SYNCHRONOUS tepat sesudahnya -- loop() TIDAK
        // PERNAH sempat jalan lagi di antara reset() dan startGrind()
        // untuk mengisi sample baru (pushRawSample() cuma dipanggil
        // dari loop(), bukan dari sini). Akibatnya startGrind() SELALU
        // menolak dengan INVALID_WEIGHT tepat setelah tare, walau HX711
        // fisik terbukti berfungsi normal (layar Debug menunjukkan
        // hasSample=YA sebelumnya -- itu dari sample LAMA sebelum tare
        // yang baru saja dihapus reset() di atas).
        //
        // FIX: ambil BEBERAPA sample gram di sini secara eksplisit
        // (readWeightGrams(), masing-masing BLOCKING lewat wait_ready()
        // internal HX711 -- lihat HX711::read() di library) dan masukkan
        // ke weightFilter, SEBELUM startGrind() dipanggil. SATU sample
        // saja TIDAK CUKUP -- computeFlowRate() butuh count_>=2 DAN
        // windowSpanMs>=WEIGHT_FILTER_MIN_WINDOW_SPAN_MS (60ms, lihat
        // weight_filter.cpp) untuk hasilkan valid=true, kalau tidak
        // startGrind() tetap menolak (dengan UNSTABLE_WEIGHT, bukan lagi
        // INVALID_WEIGHT). Wahyu mengonfirmasi HX711 board ini di mode
        // 10Hz (~100ms per sample baru) -- 3 sample berturut-turut lewat
        // wait_ready() alami sudah cukup memberi windowSpanMs ~200ms,
        // jauh di atas minimum 60ms, TANPA perlu delay() eksplisit
        // tambahan. Kalau di masa depan HX711 diganti/dikonfigurasi ke
        // rate lebih cepat (80Hz, ~12.5ms/sample), 3 sample TIDAK CUKUP
        // (span cuma ~25ms) -- kalau itu terjadi, naikkan jumlah sample
        // di sini atau tambah delay() eksplisit (lihat diskusi project).
        // BUG DITEMUKAN & DIPERBAIKI (lewat testing fisik + layar Debug
        // -- "Raw ADC belum ready" sering muncul): kondisi loop SEBELUMNYA
        // `i < 3 && hx711.isReady()` -- kalau isReady() KEBETULAN false
        // tepat di iterasi PERTAMA (wajar, HX711 10Hz berosilasi ready/
        // tidak-ready terus), loop LANGSUNG BERHENTI TANPA SATU SAMPLE
        // PUN masuk. Padahal readWeightGrams() di bawah SUDAH blocking-
        // wait sendiri lewat wait_ready() di dalam HX711::read() (lihat
        // library HX711, sudah diverifikasi) -- cek isReady() di kondisi
        // for() ini JUSTRU kontraproduktif, mencegah loop mencoba sama
        // sekali padahal readWeightGrams() cukup sabar menunggu sendiri.
        // FIX: hapus syarat isReady() dari kondisi loop, biarkan
        // readWeightGrams()/wait_ready() yang urus penantian.
        for (int i = 0; i < 3; i++) {
            float freshWeight = hx711.readWeightGrams();
            if (!isnan(freshWeight)) {
                weightFilter.pushRawSample(freshWeight, millis(), GRIND_FLOW_RATE_MAX_SANE_GPS);
            }
        }
        Serial.printf("[HX711] Auto-tare sebelum grind -- offset baru: %ld\n", freshOffset);
    }
    // Kalau HX711_CALIBRATION_SCALE masih 0.0f (belum pernah
    // dikalibrasi fisik sama sekali), SENGAJA skip auto-tare di atas
    // -- readWeightGrams() tetap NAN seperti semula, startGrind() di
    // bawah ini akan tetap menolak lewat jalur hasSample() yang sudah
    // ada (lihat grind_controller.cpp), TIDAK ada perilaku baru yang
    // diam-diam menganggap sistem siap padahal belum dikalibrasi.
    return grindController.startGrind(target_g);
}

// Dipanggil ui_screen_manager.cpp (ui_start_grind(), SETELAH grind_start()
// return false) -- SATU-SATUNYA cara UI layer baca alasan tolak, karena
// grindController itu objek `static` di file ini, TIDAK diekspos langsung
// ke UI (lihat pola project ini -- akses selalu lewat fungsi pembungkus
// seperti grind_start()). Ditambahkan untuk debug cepat tanpa Serial
// (permintaan eksplisit Wahyu, case sudah tertutup fisik) -- lihat
// ui_show_grind_reject_reason() di screen_idle.cpp untuk mapping teksnya.
AbortReason grind_last_abort_reason() {
    if (s_tareFailed) return AbortReason::INVALID_WEIGHT;
    return grindController.abortReason();
}

// Snapshot data debug -- dikumpulkan SEKALI per panggilan (bukan
// banyak getter terpisah) supaya screen_debug.cpp cukup 1 pemanggilan
// per refresh, konsisten dari titik waktu yang sama. SEMUA field di
// sini READ-ONLY dari sisi UI -- tidak ada yang mengubah state HX711/
// weightFilter/grindController. Struct DebugSnapshot didefinisikan di
// include/debug_snapshot.h (dipakai bersama main.cpp & screen_debug.cpp).

// Dipanggil screen_debug.cpp TIAP refresh (lihat ui_screen_debug_update())
// -- weightFilter/hx711 objek `static` di file ini, TIDAK diekspos
// langsung ke UI (pola sama seperti grind_last_abort_reason()).
// PERINGATAN: readRawAverage(1) di sini BLOCKING sesaat (1 sample,
// bukan 10 seperti auto-tare/command 'raw' -- SENGAJA diminimalkan
// supaya layar Debug tetap terasa responsif walau dipanggil tiap
// refresh UI, beda dari auto-tare yang cuma dipanggil SEKALI per sesi
// grind jadi wajar pakai 10 sample untuk akurasi lebih baik). Kalau
// HX711 belum isReady(), rawAdc diisi -1 sebagai penanda "tidak
// tersedia" (BUKAN 0 -- 0 valid secara teknis sebagai nilai raw,
// dashboard harus bisa bedakan "belum ada data" dari "raw = 0").
DebugSnapshot grind_get_debug_snapshot() {
    DebugSnapshot snap;
    // BUG DITEMUKAN & DIPERBAIKI (audit menyeluruh sebelum rilis, belum
    // sempat terjadi di lapangan): SEBELUMNYA readRawAverage(1) selalu
    // dipanggil di sini TANPA CEK STATUS GRIND. Kalau operator buka
    // Debug (lewat gear icon di screen_predictive_grind.cpp/
    // screen_pulse_correction.cpp, SUDAH ADA sejak sebelum layar Debug
    // ini ditambahkan) PAS SAAT grind sedang berjalan, readRawAverage(1)
    // yang BLOCKING (~100ms di HX711 10Hz, lihat catatan di sana)
    // dipanggil tiap 300ms REFRESH DARI DEBUG SCREEN -- ini bisa
    // menunda deteksi stopThreshold predictive-stop, MEMPERPARAH
    // overshoot dose (bug yang justru baru diperbaiki di v1.0.13).
    // FIX: skip readRawAverage() SAMA SEKALI kalau grind sedang aktif
    // (state bukan IDLE/COMPLETE/ABORT) -- tampilkan rawAdc=-2 sebagai
    // penanda "skip karena grind aktif" (beda dari -1="belum ready").
    GrindState currentState = grindController.state();
    bool grindActive = (currentState != GrindState::IDLE &&
                         currentState != GrindState::COMPLETE &&
                         currentState != GrindState::ABORT);
    // BUG LAMA DITEMUKAN & DIPERBAIKI (dikonfirmasi lewat laporan:
    // "Raw ADC SELALU belum ready, bahkan dari kondisi awal setelah
    // restart, sudah begitu sejak v1.0.16"): root cause SAMA PERSIS
    // dengan bug "Berat (gram) selalu NAN" yang sudah diperbaiki
    // sebelumnya -- rebutan siklus ready HX711 dengan loop() (loop()
    // baca HX711 duluan tiap iterasi, konsumsi siklus ready-nya,
    // SEBELUM Raw ADC sempat cek isReady()-nya sendiri di iterasi
    // SAMA). Field ini TIDAK PERNAH ikut diperbaiki dulu (fix lama
    // cuma menyentuh "Berat (gram)") karena waktu itu tidak ada field
    // lain yang bergantung padanya -- SEKARANG jadi masalah nyata
    // karena mode timbangan (weightGrams) di bawah BERGANTUNG ke
    // snap.rawAdc.
    //
    // FIX: pakai hx711.lastRawReading() -- CACHE raw ADC dari
    // panggilan readWeightGrams() TERAKHIR yang loop() SUDAH lakukan
    // (lihat hx711_reader.h/.cpp: raw disimpan SEBELUM dikonversi ke
    // gram, BUKAN dibuang lagi seperti dulu). TIDAK ADA panggilan
    // HX711 baru sama sekali di sini -- Debug cukup "meminjam" nilai
    // yang sudah loop() hitung, PERSIS pola yang sama dengan fix
    // "Berat (gram)" lama.
    if (grindActive) {
        snap.rawAdc = -2;
    } else if (hx711.hasLastRawReading()) {
        snap.rawAdc = hx711.lastRawReading();
    } else {
        snap.rawAdc = -1;
    }
    snap.offsetActive = hx711.currentOffset();
    snap.scaleActive = hx711.currentScale();
    // BUG DITEMUKAN & DIPERBAIKI (dilaporkan Wahyu, dikonfirmasi lewat
    // foto Debug screen + observasi "Flow valid tetap YA & bereaksi
    // real-time ke berat" tapi "Berat (gram) SELALU NAN"): root cause
    // BUKAN HX711 fisik rusak (grind selalu akurat, jadi HX711 pasti
    // sehat) -- BUKAN JUGA cuma soal timing sesaat (dikonfirmasi
    // bertahan lintas restart & tetap NAN walau ditunggu >10 detik).
    //
    // Akar masalah SEBENARNYA: hx711.readWeightGrams() di bawah cuma
    // sukses kalau hx711.isReady() true PERSIS di momen dipanggil.
    // Tapi loop() (lihat pemanggilan hx711.isReady() SEBELUM ui_tick()
    // di loop() -- loop() baca HX711 duluan tiap iterasi) SUDAH
    // "memakai" siklus ready HX711 itu SEBELUM ui_tick()/Debug screen
    // ini sempat cek isReady()-nya sendiri DI ITERASI LOOP() YANG
    // SAMA. HX711 baru saja dibaca -> otomatis "belum ready lagi"
    // (butuh ~100ms untuk sample berikutnya, siklus 10Hz) -> Debug
    // KALAH REBUTAN SIKLUS setiap kali, secara SISTEMATIS bukan
    // kebetulan acak -- makanya SELALU NAN, bukan cuma sesekali.
    //
    // "Berat (gram)" -- lihat RIWAYAT SINGKAT (3 iterasi perbaikan) di
    // atas file ini, dekat deklarasi s_debugTareOffset. Implementasi
    // AKTIF sekarang (iterasi #3): dihitung MANUAL dari snap.rawAdc
    // (SUDAH dihitung di atas, TIDAK ada panggilan HX711 tambahan)
    // dikurangi s_debugTareOffset, dibagi hx711.currentScale().
    // snap.rawAdc bisa -1 (belum ready) atau -2 (grind aktif) --
    // weightGrams ikut NAN di kedua kasus itu, konsisten dengan Raw
    // ADC di sebelahnya. !s_hasDebugTare -> NAN juga (Debug screen
    // belum pernah dibuka sejak boot, tare belum pernah terpicu).
    if (grindActive || snap.rawAdc < 0 || !s_hasDebugTare) {
        snap.weightGrams = NAN;
    } else {
        snap.weightGrams = (float)(snap.rawAdc - s_debugTareOffset) / hx711.currentScale();
    }
    snap.hasSample = weightFilter.hasSample();
    FlowRateResult flow = weightFilter.computeFlowRate();
    snap.flowValid = flow.valid;
    snap.flowRateGps = flow.valid ? flow.flowRateGps : NAN;

    // BARU -- 3 field diagnostik, lihat catatan lengkap alasan
    // penambahan di debug_snapshot.h. Ketiganya murni pembacaan
    // counter/string sudah-ada, TIDAK ada blocking call/side-effect
    // apa pun di sini -- aman dibaca kapan saja termasuk saat grind
    // aktif (beda dari rawAdc/weightGrams di atas yang sengaja
    // di-skip saat grindActive).
    snap.resetReasonStr = s_resetReasonStr;
    snap.homeGestureCount = ui_home_gesture_count();
    snap.touchRecoveryCount = lv_port_touch_recovery_count();

    diagPrefs.begin("gbwdiag", true);
    snap.lastCheckpoint = String(s_lastCpRam);
    snap.lastCheckpointMs = s_lastCpRamMs;
    snap.lastGrindWeightAtMotorStop       = diagPrefs.getFloat("lg_stop_w", NAN);
    snap.lastGrindEarlyStopG             = diagPrefs.getFloat("lg_early_g", NAN);
    snap.lastGrindWeightAtMotorOff100ms  = grindController.lastGrindWeightAtMotorOff100ms();
    snap.lastGrindWeightAtMotorOff300ms  = grindController.lastGrindWeightAtMotorOff300ms();
    snap.lastGrindFinalWeightG           = diagPrefs.getFloat("lg_final",  NAN);
    snap.lastGrindPulseCount             = diagPrefs.getInt("lg_pulses",   0);
    diagPrefs.end();

    return snap;
}

// ------------------------------------------------------------
// Dipanggil ui_screen_manager.cpp / screen_predictive_grind.cpp /
// screen_pulse_correction.cpp (tombol Stop) -- forceAbort() yang
// SESUNGGUHNYA, menggantikan TODO placeholder yang sebelumnya cuma
// navigate_to(UI_SCREEN_SET_TARGET) tanpa benar-benar menghentikan
// motor. AbortReason NONE dipakai di sini murni sebagai penanda
// "dibatalkan manual oleh operator lewat tombol Stop", BUKAN kondisi
// error -- forceAbort() sendiri yang menentukan urutan safety
// (doAbort()/stopMotorOrAbort(), lihat grind_controller.cpp).
// ------------------------------------------------------------
void grind_force_abort(void) {
    grindController.forceAbort(AbortReason::NONE);
}

// ============================================================
// MANUAL GRIND (test motor / kalibrasi grind size) -- FITUR BARU,
// permintaan eksplisit untuk kebutuhan kalibrasi burr gap sebelum
// GBW otomatis siap dipakai (HX711 belum tentu terpasang/terkalibrasi
// saat fitur ini dipakai). SENGAJA TERISOLASI TOTAL dari
// GrindController/GrindState -- TIDAK PERNAH memanggil
// grindController.startGrind()/forceAbort() ataupun transisi state
// apa pun di GrindController. Berbicara LANGSUNG ke motorController
// (GpioMotorController::start()/stop()), persis seperti test manual
// GPIO6/relay.
//
// KENAPA TERISOLASI (bukan lewat GrindController): GrindController
// didesain penuh di sekitar siklus grind-berbasis-berat (predictive
// stop, pulse correction, dst) -- memaksakan "manual toggle motor"
// masuk ke state machine itu akan menambah kompleksitas besar untuk
// kasus penggunaan yang sebenarnya sederhana (nyalakan motor, matikan
// motor). Berbagi objek motorController fisik yang SAMA (bukan
// instance terpisah) tetap aman karena hanya SATU dari GrindController
// atau manual grind yang bisa aktif dalam satu waktu -- lihat guard
// di manual_grind_toggle() di bawah.
//
// SAFETY:
// 1. DIBLOKIR kalau GrindController sedang aktif (state bukan
//    IDLE/COMPLETE/ABORT) -- mencegah dua "pemilik" motor bentrok.
// 2. Auto-stop TIMEOUT 20 detik (MANUAL_GRIND_TIMEOUT_MS) -- kalau
//    operator lupa mematikan, motor berhenti sendiri. Dicek tiap
//    loop() (lihat pemanggilan manual_grind_check_timeout() di
//    loop()), BUKAN pakai delay()/timer terpisah -- konsisten dengan
//    filosofi non-blocking di seluruh firmware ini.
// ============================================================
#define MANUAL_GRIND_TIMEOUT_MS 20000UL

static bool s_manualGrindOn = false;
static unsigned long s_manualGrindStartMs = 0;

// Dipanggil dari screen_manual_grind.cpp (tombol toggle). Return
// false kalau ditolak (GrindController sedang aktif) -- UI HARUS cek
// return value ini sebelum asumsi motor benar-benar menyala, PERSIS
// pola yang sama dengan bug ui_desync yang sudah diperbaiki di
// grind_start() (lihat catatan lengkap di atas) -- supaya kesalahan
// yang sama tidak terulang di fitur baru ini.
bool manual_grind_toggle(void) {
    if (s_manualGrindOn) {
        motorController.stop();
        s_manualGrindOn = false;
        Serial.println("[MANUAL GRIND] Motor OFF (toggle manual).");
        return true;
    }

    GrindState currentState = grindController.state();
    if (currentState != GrindState::IDLE && currentState != GrindState::COMPLETE && currentState != GrindState::ABORT) {
        Serial.println("[MANUAL GRIND] TOLAK -- sesi grind otomatis sedang aktif, tidak bisa nyalakan motor manual bersamaan.");
        return false;
    }

    motorController.start();
    s_manualGrindOn = true;
    s_manualGrindStartMs = millis();
    Serial.println("[MANUAL GRIND] Motor ON (toggle manual, auto-stop 20s).");
    return true;
}

bool manual_grind_is_on(void) {
    return s_manualGrindOn;
}

// Sisa waktu (detik, dibulatkan ke atas) sebelum auto-stop -- dipakai
// screen_manual_grind.cpp untuk countdown visual. 0 kalau motor mati.
int manual_grind_seconds_remaining(void) {
    if (!s_manualGrindOn) return 0;
    unsigned long elapsed = millis() - s_manualGrindStartMs;
    if (elapsed >= MANUAL_GRIND_TIMEOUT_MS) return 0;
    unsigned long remainingMs = MANUAL_GRIND_TIMEOUT_MS - elapsed;
    return (int)((remainingMs + 999UL) / 1000UL);  // pembulatan ke atas
}

// Dipanggil TIAP loop() (lihat loop() di bawah) -- cek timeout, matikan
// motor otomatis kalau operator lupa. TIDAK memanggil manual_grind_toggle()
// (yang punya guard GrindController) karena di titik ini kita SUDAH TAHU
// motor manual sedang ON (tidak butuh guard itu lagi), lebih langsung
// panggil motorController.stop() sendiri.
static void manual_grind_check_timeout() {
    if (!s_manualGrindOn) return;
    if (millis() - s_manualGrindStartMs >= MANUAL_GRIND_TIMEOUT_MS) {
        motorController.stop();
        s_manualGrindOn = false;
        Serial.println("[MANUAL GRIND] Auto-stop, timeout 20s tercapai.");
    }
}

// ------------------------------------------------------------
// Sinkron ARAH SEBALIKNYA: g_ui_state (Settings screen, ditulis
// operator lewat stepper +/- tolerance & max pulses) -> GrindController
// (lewat setter, snapshot-at-start -- lihat komentar lengkap di
// grind_controller.h setAccuracyToleranceG()/setMaxPulseAttempts()).
// Dipanggil TIAP loop() SEBELUM syncGrindControllerToUi() (arah
// sebaliknya) -- urutan ini tidak signifikan secara fungsional
// (kedua arah menulis field yang berbeda), tapi dikelompokkan di sini
// supaya jelas "UI menulis ke controller" dan "controller menulis ke
// UI" adalah dua alur terpisah yang tidak saling tumpang tindih
// field-nya.
//
// CATATAN PENTING: sebelum wiring ini ada, g_ui_state.accuracy_tolerance_g/
// max_pulse_attempts HANYA nilai tampilan yang TIDAK memengaruhi
// algoritma sama sekali (GrindController membaca konstanta
// GRIND_ACCURACY_TOLERANCE_G/GRIND_MAX_PULSE_ATTEMPTS langsung dari
// config.h) -- operator bisa mengubah Settings dan mengira sudah
// berefek padahal tidak. INI SUDAH DIPERBAIKI: setter di bawah
// dipanggil tiap loop, jadi perubahan stepper di Settings screen
// benar-benar tersalur ke GrindController (walau baru berlaku efektif
// di sesi grind BERIKUTNYA, bukan sesi yang sedang berjalan -- lihat
// snapshot-at-start di startGrind()).
// ------------------------------------------------------------
static void syncUiSettingsToGrindController() {
    grindController.setAccuracyToleranceG(g_ui_state.accuracy_tolerance_g);
    grindController.setMaxPulseAttempts(g_ui_state.max_pulse_attempts);
    grindController.setSettlingTimeMs(g_ui_state.settle_time_ms);  // BARU -- pola sama
    grindController.setEarlyStopG(g_ui_state.early_stop_g);
    grindController.setPostPurgeEnabled(g_ui_state.post_purge_enabled);
    grindController.setPostPurgePulseCount(g_ui_state.post_purge_pulse_count);
    grindController.setStabilityThresholdG(g_ui_state.stability_threshold_g);
}

// ------------------------------------------------------------
// Sinkron SATU ARAH: GrindController (sumber kebenaran) -> g_ui_state
// (data murni untuk presentation). Dipanggil TIAP loop() SEBELUM
// ui_tick(), supaya UI yang sedang aktif selalu lihat angka terbaru.
// Field yang TIDAK disentuh di sini: target_weight_g (diisi user
// lewat Set Target screen, murni input belum ada grind berjalan),
// wifi_connected (diisi terpisah dari OtaManager, lihat di bawah).
// accuracy_tolerance_g/max_pulse_attempts JUGA TIDAK disentuh di sini
// (arah sebaliknya -- UI ke controller -- lihat
// syncUiSettingsToGrindController() di atas; kalau disentuh di sini
// juga, akan terjadi tarik-menarik dua arah yang membingungkan: UI
// menulis nilai baru, lalu fungsi ini langsung menimpanya balik dari
// controller di loop yang sama).
// ------------------------------------------------------------
static void syncGrindControllerToUi() {
    g_ui_state.current_weight_g = grindController.currentWeightG();
    // target_absolute_g/start_weight_g -- BARU, memperbaiki bug
    // semantik dose-vs-absolute (lihat komentar lengkap di ui_common.h
    // pada field target_weight_g). GrindController::targetAbsoluteG()/
    // startWeightG() masih 0 sebelum startGrind() pertama pernah
    // dipanggil (lihat konstruktor GrindController) -- itu SENGAJA
    // konsisten dengan default g_ui_state.target_absolute_g di
    // ui_screen_manager.cpp (diisi sama dengan target_weight_g awal),
    // supaya screen yang membaca field ini sebelum grind pertama tidak
    // menerima 0 secara tiba-tiba.
    if (grindController.state() != GrindState::IDLE || grindController.result() != GrindResult::NONE) {
        // Sudah pernah/sedang startGrind() -- nilai targetAbsoluteG()/
        // startWeightG() valid, aman disalin.
        g_ui_state.target_absolute_g = grindController.targetAbsoluteG();
        g_ui_state.start_weight_g = grindController.startWeightG();
    }
    // Kalau masih IDLE murni (belum pernah grind sama sekali sejak
    // boot), g_ui_state.target_absolute_g/start_weight_g TETAP pakai
    // default dari ui_screen_manager.cpp -- tidak ditimpa 0 di sini.
    g_ui_state.flow_rate_gps = grindController.currentFlowGps();
    g_ui_state.pulse_count = grindController.pulseAttempts();
    g_ui_state.pulse_count = grindController.pulseAttempts();
    // pulse_error_g -- selama PULSE_CORRECTION, "error saat ini" =
    // currentWeight - target (BUKAN finalErrorG(), yang baru valid
    // setelah COMPLETE/ABORT). Dihitung di sini karena GrindController
    // tidak expose getter khusus untuk error live selama pulsa --
    // targetAbsoluteG()/currentWeightG() sudah public, cukup dari sini
    // tanpa perlu tambah getter baru ke GrindController.
    g_ui_state.pulse_error_g = grindController.currentWeightG() - grindController.targetAbsoluteG();
    g_ui_state.grind_duration_ms = grindController.grindDurationMs();

    // grind_success -- hanya benar-benar berarti begitu result() bukan
    // NONE (grind selesai/aborted). Screen Done yang membaca field ini
    // (lihat ui_screen_done_update()) SUDAH menghitung ulang
    // within_tolerance dari current_weight_g/target_absolute_g/
    // accuracy_tolerance_g sendiri (DIPERBAIKI dari target_weight_g --
    // lihat catatan bug dose-vs-absolute di ui_common.h) -- field
    // grind_success di sini dipertahankan untuk kompatibilitas struct
    // (mengikuti definisi di ui_common.h), diisi dari
    // GrindResult::SUCCESS supaya konsisten.
    g_ui_state.grind_success = (grindController.result() == GrindResult::SUCCESS);

    g_ui_state.wifi_connected = otaManager.isWifiConnected();
    // ble_connected SENGAJA TIDAK PERNAH disentuh di sini -- tetap
    // false selamanya (placeholder), lihat catatan ui_common.h/
    // config.h soal BLE belum diimplementasikan.
}

// ------------------------------------------------------------
// Deteksi transisi state grind (edge-triggered) -> panggil fungsi
// navigasi UI yang sesuai SEKALI saja per transisi. Dipanggil TIAP
// loop() setelah syncGrindControllerToUi().
// ------------------------------------------------------------
// Catat satu sesi grind selesai ke riwayat WebMonitor (RAM saja,
// READ-ONLY, tidak menyentuh kontrol grind/NVS). Dipanggil SEKALI
// per transisi ke COMPLETE/ABORT.
static void recordGrindForWebMonitor(GrindState finalState) {
    GrindRecord r = {};
    bool completed = (finalState == GrindState::COMPLETE);
    r.uptimeMs     = millis();
    r.durationMs   = grindController.grindDurationMs();
    r.targetDoseG  = grindController.targetDoseG();
    r.startWeightG = grindController.startWeightG();
    r.earlyStopG   = grindController.earlyStopG();
    // lastGrind* hanya bermakna untuk grind yang selesai normal.
    r.weightAtStopG = completed ? grindController.lastGrindWeightAtMotorStop()       : NAN;
    r.weightAt100G  = completed ? grindController.lastGrindWeightAtMotorOff100ms()   : NAN;
    r.weightAt300G  = completed ? grindController.lastGrindWeightAtMotorOff300ms()   : NAN;
    r.weightAfterPurgeG = completed ? grindController.lastGrindWeightAfterPurge()    : NAN;
    r.finalWeightG  = completed ? grindController.finalWeightG()                     : NAN;
    r.errorG        = completed ? grindController.finalErrorG()                      : NAN;
    r.toleranceG    = grindController.accuracyToleranceG();
    r.tolUnderG     = grindController.accuracyToleranceUnderG();
    r.settleMs      = (uint16_t)min(grindController.settlingTimeMs(), 65535UL);
    r.pulses        = (uint8_t)constrain(grindController.pulseAttempts(), 0, 255);
    r.maxPulses     = (uint8_t)constrain(grindController.maxPulseAttempts(), 0, 255);
    r.purgeOn       = grindController.postPurgeEnabled() ? 1 : 0;
    r.purgeCount    = (uint8_t)constrain(grindController.postPurgePulseCount(), 0, 255);
    r.result        = (uint8_t)grindController.result();
    r.abortReason   = (uint8_t)grindController.abortReason();
    web_monitor_push(r);
}

static void handleGrindStateTransitionForUi() {
    GrindState now = grindController.state();
    if (now == s_lastGrindState) {
        s_lastGrindState = now;
        return;
    }

    if (now == GrindState::COMPLETE || now == GrindState::ABORT) {
        // Checkpoint "cmp_*" (NVS) menandai kemajuan jalur penyelesaian: kalau layar hang,
        // layar Debug / `last_cp` di /status menunjukkan langkah terakhir yang selesai.
        saveCheckpoint("cmp_start");
        recordGrindForWebMonitor(now);
        saveCheckpoint("cmp_rec");
        diag_trace_finish(web_monitor_total());  // pasangkan trace dengan seq riwayat
        saveCheckpoint("cmp_diag");
    }

    if (now == GrindState::PULSE_CORRECTION) {
        ui_transition_to_pulse_correction();
    } else if (now == GrindState::COMPLETE || now == GrindState::ABORT) {
        // Simpan last grind data ke NVS saat grind selesai (COMPLETE saja,
        // bukan ABORT -- data karakterisasi hanya bermakna untuk grind
        // yang benar-benar selesai normal).
        if (now == GrindState::COMPLETE) {
            diagPrefs.begin("gbwdiag", false);
            diagPrefs.putFloat("lg_stop_w", grindController.lastGrindWeightAtMotorStop());
            diagPrefs.putFloat("lg_early_g",  grindController.lastGrindEarlyStopG());
            diagPrefs.putFloat("lg_final",  grindController.lastGrindFinalWeightG());
            diagPrefs.putInt("lg_pulses",   grindController.lastGrindPulseCount());
            diagPrefs.end();
            // Sinkron ke UIState untuk tampil di Done screen (COAST G)

        }
        saveCheckpoint("cmp_prefs");
        // FIX BUG (ditemukan lewat testing sistematis, dilaporkan
        // sebagai "pencet Start langsung lompat ke Finish Grind" saat
        // HX711 belum tersambung): GUARD BARU -- cuma navigasi ke Done
        // kalau screen SEKARANG memang Predictive Grind/Pulse
        // Correction (operator memang sedang di tengah sesi grind
        // aktif). SEBELUM fix ini, transisi ke ABORT (state 8, BUKAN
        // IDLE=0 -- IDLE dan ABORT sempat tertukar dalam analisis
        // sebelumnya) SELALU memicu navigasi ke Done, termasuk saat
        // startGrind() ditolak sebelum operator sempat meninggalkan
        // screen Idle/Set Target sama sekali (grind_start() gagal,
        // fix ui_desync sebelumnya sudah mencegah navigasi KE
        // Predictive Grind saat itu, tapi fungsi ini tidak tahu itu
        // dan tetap asal navigasi KELUAR ke Done).
        ui_screen_id_t current = ui_get_current_screen();
        if (current == UI_SCREEN_PREDICTIVE_GRIND || current == UI_SCREEN_PULSE_CORRECTION) {
            saveCheckpoint("cmp_ui_begin");
            ui_transition_to_done();
            saveCheckpoint("cmp_ui_end");
        }
        // Kalau current BUKAN salah satu dari itu (mis. masih Idle/Set
        // Target karena grind ditolak sebelum sempat mulai), TIDAK
        // ADA navigasi -- operator tetap di layar yang sama, cukup
        // lihat pesan TOLAK di Serial (sudah di-print GrindController
        // sendiri di startGrind()).
    }
    // Transisi lain (VALIDATING/STARTING/WAIT_FLOW_START/GRINDING/
    // WAIT_SETTLE) TIDAK butuh navigasi screen terpisah -- semuanya
    // tetap di screen Predictive Grind (sudah dinavigasi duluan oleh
    // ui_start_grind() saat tombol Start ditekan, lihat
    // ui_screen_manager.cpp), cukup diupdate datanya lewat
    // syncGrindControllerToUi() + ui_tick().

    s_lastGrindState = now;
}

// ------------------------------------------------------------
// Command Serial handler -- dipanggil dari handleSerialInput()
// di loop(). Perintah: 'grind <target>', 'gs', 'stop', 'raw'.
// ------------------------------------------------------------
static void handleGrindCommand(const String& line) {
    if (line.startsWith("grind ") || line.startsWith("GRIND ")) {
        String targetStr = line.substring(6);
        targetStr.trim();
        if (targetStr.length() == 0) {
            Serial.println("[GRIND] Format: grind <target_gram>, contoh: grind 18");
            return;
        }
        float target = targetStr.toFloat();
        if (target <= 0) {
            Serial.println("[GRIND] Target harus > 0 gram.");
            return;
        }
        grindController.startGrind(target);
    } else if (line == "stop" || line == "STOP" || line == "abort" || line == "ABORT") {
        // Setara tombol Stop di UI (screen Predictive Grind/Pulse
        // Correction) -- berguna untuk debug/uji tanpa UI terpasang.
        Serial.println("[GRIND] Force abort diminta lewat Serial.");
        grind_force_abort();
    } else if (line == "gs" || line == "GS") {
        // Diagnostik model real-time (VERSI 2) -- BUKAN lagi status
        // regresi/kesiapan kalibrasi (itu sudah dihapus, lihat
        // grind_controller.h). Tampilkan angka yang dipakai sesi
        // grind SAAT INI/TERAKHIR, supaya operator bisa lihat persis
        // apa yang terjadi.
        Serial.println("========================================");
        Serial.println("[GRIND STATUS -- FIXED STOP]");
        Serial.printf("  Early Stop G                            : %.2fg\n", grindController.earlyStopG());
        Serial.printf("  Target                                  : %.2f g\n", grindController.targetAbsoluteG());
        Serial.printf("  Current weight                          : %.2f g\n", grindController.currentWeightG());
        Serial.printf("  final_weight_g (sesi ini/terakhir)      : %.3f g\n", grindController.finalWeightG());
        Serial.printf("  final_error_g (final - target)          : %+.3f g\n", grindController.finalErrorG());
        Serial.println("========================================");
        Serial.printf("  State grind sekarang: %d, result: %d, abortReason: %d\n",
                      (int)grindController.state(), (int)grindController.result(), (int)grindController.abortReason());
        Serial.println("  CATATAN: GRIND_LATENCY_TO_COAST_RATIO adalah TITIK AWAL (1.0), belum tentu akurat untuk hardware ini.");
        Serial.println("  Tuning: ubah Early Stop G di Grind Parameters, lihat Pulses di Debug screen.");
    } else if (line == "raw" || line == "RAW") {
        // Debug -- baca beberapa sample mentah HX711 langsung (blocking),
        // berguna untuk verifikasi wiring/kalibrasi tanpa perlu proses
        // kalibrasi penuh.
        Serial.println("[HX711] Baca 10 sample mentah (rata-rata)...");
        long raw = hx711.readRawAverage(10);
        Serial.printf("[HX711] Raw average: %ld\n", raw);
        if (HX711_CALIBRATION_SCALE != 0.0f) {
            float grams = (raw - HX711_CALIBRATION_OFFSET) / HX711_CALIBRATION_SCALE;
            Serial.printf("[HX711] Dengan kalibrasi config.h saat ini: %.2f g\n", grams);
        } else {
            Serial.println("[HX711] Kalibrasi (HX711_CALIBRATION_SCALE) belum diisi di config.h.");
        }
    } else {
        Serial.println("[GRIND] Perintah: 'grind <target_gram>' mulai grind, 'gs' status sesi, 'stop' abort.");
        Serial.println("[HX711] Perintah: 'raw' baca sample mentah (debug wiring/kalibrasi).");
    }
}

static void handleSerialInput() {
    if (!Serial.available()) return;
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) return;
    handleGrindCommand(line);
}

void setup() {
    Serial.begin(115200);
    delay(1000);
    captureResetReason();  // BARU -- paling awal, lihat catatan lengkap di captureResetReason()/s_resetReasonStr di atas
    loadSettingsFromNVS();  // BARU -- muat 4 setting UI dari flash SEBELUM apa pun membaca g_ui_state, lihat catatan lengkap di loadSettingsFromNVS()

    // Load checkpoint NVS terakhir ke RAM -- supaya Debug screen setelah
    // reboot/crash tetap menampilkan checkpoint terakhir sebelum crash,
    // bukan "(belum ada)". s_lastCpRam dan s_lastCpRamMs diisi di sini
    // sekali saat boot, lalu diupdate real-time oleh saveCheckpoint().
    {
        diagPrefs.begin("gbwdiag", true);
        String cp = diagPrefs.getString("last_cp", "(belum ada)");
        unsigned long cpMs = diagPrefs.getULong("last_cp_ms", 0);
        diagPrefs.end();
        strncpy(s_lastCpRam, cp.c_str(), sizeof(s_lastCpRam) - 1);
        s_lastCpRam[sizeof(s_lastCpRam) - 1] = '\0';
        s_lastCpRamMs = cpMs;
    }
    Serial.println("\n=== GBW Firmware -- HARDWARE FINAL (GPIO + HX711 + WiFi OTA) ===");
    Serial.println("Kontrol grind: GPIO motor + polling HX711, TIDAK bergantung WiFi.");
    Serial.println("WiFi HANYA untuk OTA update firmware (lihat ota_manager.h).");

    Serial.printf("[MOTOR] GPIO pin %d (activeHigh=%s) -- pastikan sudah lewat relay module (paralel microswitch), lihat WIRING.md\n",
                  MOTOR_GPIO_PIN, MOTOR_GPIO_ACTIVE_HIGH ? "true" : "false");
    // begin() -- inisialisasi hardware SEBENARNYA (pinMode + pastikan
    // motor OFF sejak awal) dipanggil EKSPLISIT di sini, SETELAH
    // Serial.begin() di atas (per review: constructor GpioMotorController
    // TIDAK LAGI menyentuh hardware/Serial sama sekali, lihat
    // motor_controller.h/.cpp untuk alasan lengkap -- motorController
    // dideklarasikan `static` global, constructor-nya berjalan
    // SEBELUM setup(), jadi akses hardware/Serial harus ditunda
    // sampai di sini).
    motorController.begin();

    Serial.println("[HX711] Init...");
    if (!hx711.begin()) {
        Serial.println("[HX711] GAGAL init -- cek wiring DOUT/SCK/VCC/GND (lihat WIRING.md). Firmware tetap lanjut, tapi berat tidak akan terbaca.");
    }
    // Scale HX711 -- BARU: baca dari NVS DULU (diisi wizard kalibrasi
    // 2-titik, lihat calibWizardSave()), fallback ke HX711_CALIBRATION_SCALE
    // config.h kalau NVS belum pernah ditulis (board baru/belum pernah
    // pakai wizard). Pola read-only-begin() SAMA seperti
    // loadSettingsFromNVS() di atas.
    settingsPrefs.begin("gbw", true);
    float activeScale = settingsPrefs.getFloat("hx_scale", HX711_CALIBRATION_SCALE);
    settingsPrefs.end();
    hx711.setCalibration(HX711_CALIBRATION_OFFSET, activeScale);
    if (activeScale != HX711_CALIBRATION_SCALE) {
        Serial.printf("[HX711] Scale dari NVS (wizard kalibrasi): %.4f (config.h default: %.4f, diabaikan)\n",
                      activeScale, HX711_CALIBRATION_SCALE);
    }
    if (activeScale == 0.0f) {
        Serial.println("[HX711] PERINGATAN -- kalibrasi (HX711_CALIBRATION_OFFSET/SCALE) BELUM diisi di config.h.");
        Serial.println("[HX711] Ikuti README bagian 'Cara kalibrasi HX711' sebelum kalibrasi/grind dipakai.");
    } else if (hx711.isReady()) {
        // Tare kosmetik SEKALI saat boot -- MURNI supaya indikator warna
        // "portafilter terpasang" di layar Idle (screen_idle.cpp, bandingkan
        // current_weight_g absolut ke PORTAFILTER_DETECT_THRESHOLD_G) tidak
        // salah nyala sebelum grind pertama ditekan (HX711_CALIBRATION_OFFSET
        // di config.h SENGAJA 0L -- lihat catatan di sana). TIDAK menggantikan
        // auto-tare per sesi di grind_start(): kalau load cell KEBETULAN sudah
        // ada beban saat boot (portafilter sudah terpasang), indikator ini
        // cuma salah SESAAT sampai grind pertama ditekan -- validasi/akurasi
        // grind TIDAK terpengaruh sama sekali (tare grind_start() tetap jalan
        // independen). isReady() dicek dulu supaya tidak blocking kalau HX711
        // belum siap kirim sample pertama (hindari readRawAverage() macet).
        long bootOffset = hx711.readRawAverage(10);
        hx711.setCalibration(bootOffset, activeScale);
        Serial.printf("[HX711] Tare kosmetik saat boot -- offset awal: %ld\n", bootOffset);
    }

    Serial.println("[INIT] Serial command handler siap.");

    // WiFi+OTA dimulai TERAKHIR (setelah motor/HX711/calibrator siap)
    // -- non-blocking, tidak menunda inisialisasi komponen kontrol
    // grind yang jauh lebih kritis. Kalau WiFi lambat/gagal connect,
    // firmware tetap lanjut normal (lihat catatan isolasi di
    // ota_manager.h).
    otaManager.begin();
    web_monitor_begin();  // hanya reset state; server baru nyala setelah WiFi connect
    {
        // Info boot untuk /status: reset reason + checkpoint NVS terakhir dari boot sebelumnya.
        Preferences bp;
        String lastCp = "";
        if (bp.begin("gbwdiag", true)) {
            lastCp = bp.getString("last_cp", "");
            bp.end();
        }
        web_monitor_set_boot_info(s_resetReasonStr, lastCp.c_str());
    }

    // UI LVGL diinit PALING TERAKHIR -- setelah semua komponen kontrol
    // grind & OTA siap. lv_port_init() HARUS dipanggil SEBELUM
    // ui_init() (LVGL core + display/touch driver harus siap sebelum
    // ui_init() membuat screen pertama lewat lv_obj_create()/dkk).
    // ui_init() sendiri TIDAK menyentuh GrindController/HX711/motor
    // sama sekali (murni bikin display + navigate ke screen Idle
    // pertama kali), jadi urutan ini aman.
    // g_ui_state.target_weight_g/accuracy_tolerance_g/
    // max_pulse_attempts sudah punya default dari config.h (lihat
    // inisialisasi struct di ui_screen_manager.cpp) sebelum operator
    // sempat ubah lewat Set Target/Settings screen.
    Serial.println("[UI] Init LVGL + display/touch driver...");
    lv_port_init();
    ui_init();
    Serial.println("[UI] LVGL siap.");

    Serial.println("\nSetup selesai.");
    Serial.println("[GRIND] Perintah: 'grind <target>' mulai, 'gs' status, 'stop' abort.");
    Serial.println("[HX711] 'raw' baca sample mentah untuk debug wiring/kalibrasi.");
    Serial.println("[OTA] Status WiFi/OTA akan tercetak begitu connect (lihat log di atas beberapa detik lagi).");
}

void loop() {
    handleSerialInput();

    // HX711 dibaca via POLLING
    if (hx711.isReady()) {
        float rawWeight = hx711.readWeightGrams();
        unsigned long sampleTimestampMs = millis();

        if (!isnan(rawWeight)) {
            // Idle: lonjakan mendadak (cup diletakkan/diangkat) itu wajar,
            // bukan outlier -- pakai batas longgar supaya current_weight_g
            // tidak butuh puluhan detik untuk "mengejar" berat cup.
            // Grinding tetap ketat (GRIND_FLOW_RATE_MAX_SANE_GPS) supaya
            // deteksi outlier flow tetap efektif selama proses grind.
            // IDLE/COMPLETE/ABORT = tidak ada grind aktif (state tidak
            // pernah kembali ke IDLE setelah grind pertama).
            GrindState gs = grindController.state();
            bool noActiveGrind = (gs == GrindState::IDLE || gs == GrindState::COMPLETE || gs == GrindState::ABORT);
            float maxSaneFlowGps = noActiveGrind
                                        ? GRIND_FLOW_RATE_MAX_SANE_IDLE_GPS
                                        : GRIND_FLOW_RATE_MAX_SANE_GPS;
            bool accepted = weightFilter.pushRawSample(rawWeight, sampleTimestampMs, maxSaneFlowGps);
            if (accepted) {
                grindController.onWeightSample(rawWeight, sampleTimestampMs);
                // DIAGNOSTIK read-only (default OFF): salin sampel ke buffer trace.
                diag_trace_sample(sampleTimestampMs, rawWeight, weightFilter.latestWeight(),
                                  (int)grindController.state(), motorController.isOn());
            }
        }
    }

    manual_grind_check_timeout();
    grindController.update();

    // OTA update() SETELAH kontrol grind -- prioritas urutan: kontrol
    // grind dulu (HX711 + calibrator + grindController), OTA
    // belakangan. allowOtaHandling = true HANYA kalau GrindController
    // sedang IDLE atau sudah selesai (COMPLETE/ABORT) -- SELAMA grind
    // aktif berjalan (VALIDATING s/d PULSE_CORRECTION, TERMASUK
    // POST_PURGE yang BARU -- state ini juga bukan IDLE/COMPLETE/
    // ABORT jadi otomatis ikut ter-cover oleh pengecekan negasi di
    // bawah, TIDAK perlu ditambah eksplisit), OTA di-skip total pada
    // iterasi ini (lihat komentar lengkap di ota_manager.h) supaya
    // upload OTA tidak bisa mengganggu timing predictive-stop/purge,
    // bukan lagi cuma soal disiplin operator.
    bool grindIsIdle = (grindController.state() == GrindState::IDLE ||
                         grindController.state() == GrindState::COMPLETE ||
                         grindController.state() == GrindState::ABORT);
    otaManager.update(grindIsIdle);
    diag_trace_tick(millis());
    web_monitor_update(otaManager.isWifiConnected(), grindIsIdle,
                       grindController.currentWeightG(),
                       grindController.currentFlowGps(),
                       (int)grindController.state());

    // ------------------------------------------------------------
    // UI LVGL -- PALING TERAKHIR di loop(), setelah semua keputusan
    // kontrol grind sudah diambil untuk iterasi ini. Urutan:
    //   0) sync g_ui_state Settings (tolerance/max pulses) -> GrindController
    //      (arah UI->controller, satu-satunya arah ini di seluruh
    //      sinkronisasi -- lihat syncUiSettingsToGrindController())
    //   1) sync data terbaru GrindController -> g_ui_state (arah
    //      sebaliknya, controller->UI, untuk field lain semuanya)
    //   2) cek transisi state (edge-triggered) -> navigasi screen
    //      kalau perlu (PULSE_CORRECTION/COMPLETE/ABORT)
    //   3) ui_tick() -- update angka/redraw widget di screen yang
    //      sedang aktif berdasarkan g_ui_state (murni set_text/
    //      set_value dkk, TIDAK menyentuh LVGL timer/render internal)
    //   4) lv_port_tick() -- proses render+animasi LVGL sesungguhnya
    //      (lv_tick_inc() + lv_timer_handler()), HARUS dipanggil
    //      setelah ui_tick() supaya perubahan widget di atas ikut
    //      ter-render di siklus yang sama.
    // UI TIDAK PERNAH mempengaruhi KEPUTUSAN kontrol grind yang sudah
    // diambil di atas pada iterasi loop() yang sama (murni konsumen
    // data untuk itu) -- TAPI operator BISA mengubah parameter
    // tolerance/max-pulses lewat Settings, yang tersalur ke
    // GrindController lewat langkah 0) di atas dan baru berlaku efektif
    // di sesi startGrind() BERIKUTNYA (snapshot-at-start, lihat
    // grind_controller.h).
    // ------------------------------------------------------------
    syncUiSettingsToGrindController();
    syncGrindControllerToUi();
    handleGrindStateTransitionForUi();
    ui_tick();
    lv_port_tick();

    delay(5);  // jeda kecil -- HX711 default rate ~10-80Hz, tidak perlu polling lebih cepat dari itu
}
