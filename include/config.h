#pragma once

#include <math.h>

// ============================================================
// KONFIGURASI HARDWARE FINAL -- GPIO motor + HX711 load cell + WiFi
// (OTA saja)
// ============================================================
// PENTING soal WiFi di firmware ini: WiFi HANYA dipakai untuk OTA
// update firmware, SAMA SEKALI TIDAK dipakai untuk jalur kontrol
// grind (motor tetap GPIO murni, timbangan tetap HX711 murni,
// keduanya TIDAK bergantung WiFi sama sekali -- kalau WiFi gagal
// connect, grinding tetap berfungsi normal). Ini beda dari firmware
// Tasmota+BLE lama yang WiFi-nya kritis untuk kontrol motor.
//
// Status bar UI (lihat src/ui/ui_common.h) menampilkan indikator
// "SCALE" (HX711 siap) dan "PLUG" (motor/relay siap) -- BUKAN
// indikator WiFi/BLE, karena WiFi/BLE bukan bagian jalur kontrol
// grind yang perlu dipantau operator saat proses grinding.
//
// Lihat WIRING.md untuk diagram lengkap + peringatan keselamatan
// SEBELUM menyambung apa pun secara fisik. Nilai pin di bawah cocok
// untuk ESP32-C6 DevKit -- SESUAIKAN kalau board/breakout kamu beda.
//
// PIN MOTOR & HX711 -- DIPINDAH dari GPIO4/5/6 (default lama) karena
// BENTROK TERKONFIRMASI dengan board display ESP32-C6-Touch-AMOLED-1.64
// (lihat src/ui/lv_port.h & vendor-reference/ untuk detail lengkap):
// GPIO4/5 dipakai QSPI ke panel AMOLED (LCD_DATA0/DATA1, berbagi bus
// SPI2 fisik dengan SD card juga) -- terverifikasi langsung dari
// source resmi vendor, BUKAN dugaan. GPIO4/5 SELALU aktif dipakai
// display begitu lv_port_init() dipanggil, jadi motor/HX711 TIDAK
// BOLEH pakai pin itu lagi begitu UI LVGL disambungkan (lihat
// main.cpp/lv_port.cpp).
//
// Pin baru dipilih dari daftar GPIO yang bebas dari display/touch/
// IMU/SD card/BOOT button DAN dari fungsi hardware khusus ESP32-C6
// lain (strapping pin, USB-JTAG -- lihat catatan penting di
// HX711_SCK_PIN di bawah, ini koreksi dari draft sebelumnya yang
// sempat salah pakai GPIO12/USB-JTAG). GPIO yang benar-benar aman
// dipakai bebas: GPIO2, GPIO3, GPIO6, GPIO16, GPIO17, GPIO21, GPIO22,
// GPIO23 (GPIO9 dihindari karena BOOT button/strapping, GPIO12/13
// dihindari karena USB-JTAG -- lihat detail di bawah). Prioritas
// pemilihan: KEBENARAN FUNGSI (tidak bentrok strapping/USB-JTAG/
// display) di atas simetri kabel kiri-kanan -- simetri hanya dipakai
// sebagai tie-breaker kalau beberapa kandidat pin sama-sama aman.
//
// PIN MOTOR: ke sisi kontrol/IN relay module yang dipasang PARALEL
// dengan microswitch fisik Eureka (WAJIB, jangan sambung langsung ke
// microswitch/motor tanpa relay module rated AC mains -- lihat
// WIRING.md). GPIO6 dipilih (kolom kiri, dekat GND) -- aman dipakai
// sebagai output digital biasa di ESP32-C6 (bukan strapping pin,
// bukan USB-JTAG, tidak bentrok dengan flash SPI internal --
// terverifikasi dari datasheet resmi Espressif ESP32-C6 v1.5).
#define MOTOR_GPIO_PIN          6
#define MOTOR_GPIO_ACTIVE_HIGH  true   // ganti ke false kalau modul relay yang dipakai active-LOW pada sisi IN (verifikasi fisik dulu, lihat WIRING.md)

// PIN HX711: bit-bang GPIO biasa (bukan pin fungsi khusus), jadi
// portable ke pin manapun -- yang penting DOUT bisa dibaca input,
// SCK bisa jadi output. DOUT di kolom kiri (GPIO2, menyeimbangkan
// dengan MOTOR_GPIO_PIN di atas -- total 2 kabel kiri), SCK di kolom
// kiri juga (GPIO3) -- lihat catatan penting di bawah soal kenapa
// BUKAN GPIO12.
//
// PENTING -- GPIO12 DIHINDARI (bukan lagi dipakai, versi sebelumnya
// salah): GPIO12 dan GPIO13 adalah pin default USB Serial/JTAG
// Controller di ESP32-C6 (terverifikasi dari ESP-IDF Programming
// Guide & datasheet resmi Espressif: "GPIO12 and GPIO13 are used by
// USB-JTAG by default. If they are reconfigured to operate as normal
// GPIOs, USB-JTAG functionality will be disabled."). Firmware ini
// memakai `-DARDUINO_USB_MODE=1` dan `-DARDUINO_USB_CDC_ON_BOOT=1`
// (lihat platformio.ini) -- artinya Serial monitor project ini
// BERGANTUNG pada USB Serial/JTAG Controller, yang justru memakai
// GPIO12/13. Memakai GPIO12 untuk HX711_SCK akan bentrok LANGSUNG
// dengan fungsi Serial/upload/debug yang krusial untuk development
// project ini -- SEKARANG DIPINDAH ke GPIO3.
//
// GPIO3 dipilih sebagai gantinya karena: (1) BUKAN strapping pin --
// strapping pin resmi ESP32-C6 hanya GPIO4, GPIO5, GPIO8, GPIO9,
// GPIO15 (datasheet Espressif ESP32-C6 v1.5, Section 2.3.4/2.3.5);
// (2) BUKAN dipakai USB-JTAG (GPIO12/13); (3) TIDAK bentrok dengan
// display/touch/IMU/SD card board ESP32-C6-Touch-AMOLED-1.64 (lihat
// src/ui/lv_port.h). GPIO3 di kolom kiri header board yang sama
// dengan GPIO2/GPIO6 -- total 3 kabel kiri untuk motor+HX711, TIDAK
// lagi seimbang kiri/kanan seperti versi sebelumnya (yang salah
// karena GPIO12 tidak aman dipakai), tapi ini prioritas yang benar:
// keamanan/kebenaran fungsi USB Serial/JTAG lebih penting daripada
// simetri kabel murni.
#define HX711_DOUT_PIN          2
#define HX711_SCK_PIN           3
#define HX711_GAIN               128   // channel A, gain 128 -- default paling umum, lihat datasheet HX711 kalau load cell butuh gain lain

// ============================================================
// KONFIGURASI WIFI -- SESUAIKAN DENGAN SETUP KAMU
// ============================================================
// SSID/password di-hardcode (sama pola dengan firmware Tasmota+BLE
// lama), BUKAN captive portal -- keputusan eksplisit, lihat diskusi.
// WiFi selalu aktif & connect terus sejak boot (bukan on-demand),
// supaya GitHub OTA bisa dipakai kapan saja tanpa perlu ke lokasi
// fisik alat (asal hotspot yang dipakai punya akses internet).
#define OTA_WIFI_SSID       "Testes"
#define OTA_WIFI_PASSWORD   "qwer1234"

// OTA_HOSTNAME/OTA_PASSWORD (dipakai ArduinoOTA/espota.py) SUDAH
// DIHAPUS -- ArduinoOTA dihapus total, lihat catatan lengkap di
// ota_manager.h. GitHub OTA (di bawah) tidak butuh hostname/password
// lokal seperti ini -- otentikasinya cukup lewat sifat repo publik
// GitHub itu sendiri (siapa saja bisa baca release publik).

// ============================================================
// GITHUB OTA -- satu-satunya mekanisme update firmware wireless di
// firmware ini (menggantikan ArduinoOTA yang dihapus total), dipicu
// manual lewat tombol di Settings. Device men-download firmware.bin
// dari GitHub Release lewat HTTPS (device yang menarik data, koneksi
// TCP tunggal mengalir penuh) -- jauh lebih cepat dibanding pola lama
// espota.py yang mendorong data chunk-per-chunk (1024 byte) dengan
// acknowledgment round-trip tiap chunk, yang terbukti SANGAT lambat
// di jaringan hotspot HP (~2 detik per chunk), walau link WiFi-nya
// sendiri sehat (dikonfirmasi lewat ping normal ~20-100ms sebelum
// keputusan pindah ke skema ini diambil).
//
// Repo GitHub publik project ini -- https://github.com/wahyupras90/gbw_manuale
// Release TERBARU di repo ini WAJIB punya asset bernama persis
// GITHUB_OTA_ASSET_NAME (lihat di bawah) supaya tombol Check for
// Update di Settings bisa menemukannya.
#define GITHUB_OTA_OWNER    "wahyupras90"
#define GITHUB_OTA_REPO     "gbw_manuale"

// Nama file asset .bin yang dicari di GitHub Release TERBARU (release
// workflow kamu harus attach file dengan nama PERSIS ini). Kalau nama
// asset di release tidak cocok persis, GithubOtaManager akan gagal
// menemukan URL download dan melaporkan error (lihat github_ota.cpp).
#define GITHUB_OTA_ASSET_NAME  "firmware.bin"

// KALIBRASI HX711 -- SCALE MENTAH (DATAR/FLAT), lihat catatan
// riwayat di bawah untuk kenapa nilainya sudah direvisi sejak
// kalibrasi awal.
//
// PENTING: load cell terpasang MIRING di case final (bukan datar),
// sehingga bacaan mentah HX711 di sudut miring lebih KECIL dari berat
// aktual (F_LC = W * cos(theta)). Karena HX711_CALIBRATION_SCALE_FLAT
// di bawah dikalibrasi dalam kondisi DATAR, koreksi sudut WAJIB
// diterapkan terpisah -- lihat LOAD_CELL_TILT_ANGLE_DEG di bawah.
// Kalau suatu saat scale ini dikalibrasi ULANG langsung dalam kondisi
// terpasang final (sudah miring), maka LOAD_CELL_TILT_ANGLE_DEG harus
// diset ke 0.0f -- JANGAN mengoreksi sudut dua kali (double
// correction), lihat catatan LOAD_CELL_TILT_ANGLE_DEG.
//
// RIWAYAT: nilai 2022.88f (kalibrasi awal) TERBUKTI TIDAK LAGI AKURAT
// setelah verifikasi ulang lewat mode timbangan Debug -- 3 sampel
// independen (21.3g->19.8g, 68.3g->63.5g, 313.6g->291.5g) semua
// menunjukkan rasio bacaan/aktual konsisten ~0.9296 (stdev <0.0002,
// BUKAN noise/linearitas, murni scale factor salah) SETELAH koreksi
// sudut 15.5 derajat sudah diterapkan -- artinya baseline flat itu
// sendiri sudah drift/tidak akurat lagi (load cell atau mounting
// bergeser sejak kalibrasi 2022.88f dilakukan), BUKAN soal sudutnya
// salah. Bacaan lebih KECIL dari aktual berarti scale yang dipakai
// TERLALU BESAR, jadi baseline flat diturunkan (bukan dinaikkan).
// Direvisi ke 1880.49f (= scale_lama_efektif 2099.23 dikali rasio
// 0.9296, lalu dibagi CF(15.5deg)=1.0377) -- diverifikasi ulang
// terhadap ketiga sampel, error <0.03g di semua titik. KALAU error
// serupa muncul lagi di masa depan, ulangi kalibrasi 3-titik ini
// (beban kecil/sedang/besar via mode timbangan Debug) daripada
// menebak -- root cause paling mungkin adalah drift load cell, bukan
// bug kode (formula sudah diverifikasi bersih, lihat
// hx711_reader.cpp/debug scale mode).
#define HX711_CALIBRATION_SCALE_FLAT   1880.49f   // units per gram, load cell DATAR (tanpa koreksi sudut) -- direvisi dari 2022.88f, lihat RIWAYAT di atas

// Sudut kemiringan load cell dari horizontal, dalam derajat.
// UBAH ANGKA INI SAJA kalau sudut mounting berubah di masa depan --
// tidak perlu kalibrasi ulang HX711_CALIBRATION_SCALE_FLAT dari nol.
// Nilai 15.5 derajat berasal dari brief pengujian load cell miring
// (9 sampel, rentang 21.2-452.9g, rasio bacaan/aktual ~0.964,
// CF_angle = 1/cos(15.5deg) ~= 1.0377). Set ke 0.0f untuk menonaktifkan
// koreksi (misal kalau HX711_CALIBRATION_SCALE_FLAT sudah dikalibrasi
// ulang langsung dalam kondisi miring final).
#define LOAD_CELL_TILT_ANGLE_DEG       15.5f

// Faktor koreksi dan scale efektif, dihitung sekali dari dua nilai di
// atas -- JANGAN edit langsung, ubah FLAT atau ANGLE_DEG saja. "const"
// (bukan "constexpr") sengaja dipakai karena cosf() tidak dijamin
// constexpr-safe di semua toolchain GCC/ESP32 -- nilainya tetap
// dihitung satu kali saat static-init, sebelum setup() berjalan.
static const float LOAD_CELL_TILT_CORRECTION = 1.0f / cosf(LOAD_CELL_TILT_ANGLE_DEG * (float)M_PI / 180.0f);
static const float HX711_CALIBRATION_SCALE_CORRECTED = HX711_CALIBRATION_SCALE_FLAT * LOAD_CELL_TILT_CORRECTION;

// OFFSET SENGAJA tetap 0L secara permanen -- JANGAN diisi angka tetap
// dari kalibrasi manapun. Raw baseline (nol) terbukti drift signifikan
// (>900 unit antar sesi, ~0.45g setara pada scale di atas -- 4.5x
// tolerance minimum 0.1g) bahkan setelah 1 jam menyala tanpa load cell
// disentuh. Sebagai gantinya, firmware melakukan AUTO-TARE tiap kali
// grind_start() dipanggil (lihat main.cpp) -- offset RUNTIME diambil
// segar dari readRawAverage() setiap sesi lewat hx711.setCalibration(),
// TIDAK PERNAH dari nilai tetap di sini. HX711_CALIBRATION_OFFSET di
// bawah ini HANYA dipakai sebagai nilai awal sebelum grind pertama kali
// dipanggil (mis. indikator UI Idle sebelum ada sesi grind sama sekali)
// -- boleh tetap 0L, TIDAK memengaruhi akurasi grind karena selalu
// ditimpa auto-tare sebelum startGrind() membaca berat apa pun.
#define HX711_CALIBRATION_OFFSET       0L
#define HX711_CALIBRATION_SCALE        HX711_CALIBRATION_SCALE_CORRECTED   // units per gram, SUDAH termasuk koreksi sudut -- lihat catatan di atas

// Ambang batas berat ABSOLUT (bukan dose) untuk anggap portafilter/
// wadah "terpasang" di layar Idle -- MURNI indikator visual (warna
// label berat berubah abu-abu <-> putih), TIDAK memengaruhi validasi
// startGrind() sama sekali (itu tetap pakai cek flow-rate stabil di
// GrindController::startGrind(), independen dari konstanta ini).
// Nilai default 50g dipilih supaya noise timbangan kosong (biasanya
// +-1-2g) tidak memicu status "terpasang" palsu, sementara cukup
// rendah untuk portafilter kosong paling ringan sekalipun (umumnya
// >150g). Sesuaikan kalau perlu.
#define PORTAFILTER_DETECT_THRESHOLD_G   50.0f

// ============================================================
// TARGET GRIND
// ============================================================
#define TARGET_WEIGHT_G   18.0f

// ============================================================
// KONSTANTA ALGORITMA -- disalin persis dari grind_control.h
// upstream (jaapp/smart-grind-by-weight), sama seperti gbw_sim.py
// ============================================================
// KOREKSI (ditemukan lewat testing fisik -- grind target 5g hasil
// 5.09g, error 0.09g ditandai "OUT OF TOLERANCE" padahal Settings
// batas bawah minus SUDAH dinaikkan ke 0.1f, lihat screen_settings.cpp
// tolerance_minus_cb()): default di sini TIDAK IKUT diubah saat itu,
// masih warisan referensi upstream 0.03f -- inkonsistensi (default
// SISTEM di bawah batas bawah yang bisa dipilih lewat UI-nya sendiri).
// Dinaikkan ke 0.1f supaya konsisten dengan keputusan tolerance
// minimum berdasarkan keterbatasan fisik load cell YZC-131 (non-
// linearity+repeatability datasheet ~0.3-0.5g F.S. worst case).
#define GRIND_ACCURACY_TOLERANCE_G           0.1f

// PITA SUKSES ASIMETRIS (v1.0.63): lebih baik kelebihan daripada kekurangan.
//   batas ATAS  = toleransi di Settings (accuracyToleranceG_)
//   batas BAWAH = min(toleransi Settings, GRIND_TOLERANCE_UNDER_G)
// Contoh dengan Settings 0.10 g dan nilai di bawah 0.05 g:
//   sukses bila final - target berada di [-0.05, +0.10] g.
// Kurang dari batas bawah -> pulse koreksi; lebih dari batas atas ->
// INACCURATE (tidak ada koreksi untuk kelebihan, perilaku lama).
#define GRIND_TOLERANCE_UNDER_G              0.05f
#define GRIND_MAX_PULSE_ATTEMPTS             10
#define GRIND_FLOW_DETECTION_THRESHOLD_GPS   0.5f
#define GRIND_FLOW_RATE_MIN_SANE_GPS         1.0f
#define GRIND_FLOW_RATE_MAX_SANE_GPS         3.0f
#define GRIND_FLOW_RATE_MAX_SANE_IDLE_GPS    200.0f  // longgar saat Idle -- lonjakan cup diletakkan wajar, bukan outlier
#define GRIND_PULSE_FLOW_RATE_FALLBACK_GPS   1.5f
#define GRIND_SCALE_PRECISION_SETTLING_TIME_MS  500
// (BUG DITEMUKAN & DIHAPUS lewat audit config: "GRIND_MOTOR_SETTLING_TIME_MS
// = 200" sempat ada di sini, TIDAK PERNAH dipakai di kode manapun --
// bahkan tidak disebut di komentar. Konstanta mati, dihapus.)

// ============================================================
// GRIND_CONTROLLER -- konstanta predictive-stop & safety
// (spesifikasi dikunci setelah diskusi & verifikasi source code
// upstream jaapp/smart-grind-by-weight -- lihat grind_controller.h
// untuk penjelasan lengkap)
//
// MODEL PREDICTIVE STOP: diganti dari regresi statistik
// (coastWeightG = a*flowAtStop + b, dari dataset kalibrasi terpisah)
// menjadi model REAL-TIME per-sesi, mengikuti pendekatan upstream:
//   grind_latency_ms = waktu motor ON -> flow pertama terdeteksi
//                       (>= GRIND_FLOW_DETECTION_THRESHOLD_GPS,
//                       window konfirmasi GRIND_LATENCY_CONFIRMATION_MS)
//   coast_time_ms     = grind_latency_ms * GRIND_LATENCY_TO_COAST_RATIO
//   motor_stop_target_weight_g = flow_now_gps * coast_time_ms / 1000
//   STOP saat currentWeight >= targetWeight - motor_stop_target_weight_g
//
// Alasan: perubahan grind size/kopi otomatis tercermin di flow_now
// dan grind_latency_ms SESI ITU SENDIRI -- tidak perlu tahu grind
// size, tidak perlu dataset kalibrasi dari kondisi sebelumnya, tidak
// ada risiko regresi basi saat kondisi berubah.
//
// GRIND_LATENCY_TO_COAST_RATIO mengonversi T_onset (mudah diukur
// real-time) ke estimasi coast/T_stop (yang secara fisik BERBEDA --
// waktu motor ON sampai flow pertama BUKAN sama dengan waktu OFF
// sampai flow berhenti). Rasio ini FIXED untuk versi pertama (bukan
// adaptif), dikalibrasi via LatencyCalibrator (lihat perannya yang
// baru di bawah) -- BUKAN diwarisi begitu saja dari default upstream
// (1.0), karena karakteristik hardware kita berbeda (GPIO instan vs
// motor/relay upstream).
// ============================================================
#define GRIND_LATENCY_CONFIRMATION_MS   500UL    // window konfirmasi flow pertama -- persis meniru upstream
#define GRIND_LATENCY_TO_COAST_RATIO    1.0f     // TITIK AWAL eksperimen, WAJIB dikalibrasi ulang dari data GPIO+HX711 kita -- lihat README

// KONFIRMASI dari 2 audit independen: grindLatencyMs_ (candidateFlowStartMs_
// - motorStartedMs_) SEBELUMNYA tidak punya batas atas sama sekali --
// kalau flow butuh waktu lama untuk terdeteksi (hopper hampir kosong,
// biji tersangkut sesaat, dst; batas realistis terpanjang adalah
// GRIND_STALL_TIMEOUT_MS di atas sebelum STALL abort terpicu), nilai
// grindLatencyMs_ yang anomali besar itu langsung dipakai mentah ke
// coastTimeMs = grindLatencyMs_ * GRIND_LATENCY_TO_COAST_RATIO --
// menghasilkan motorStopTargetWeightG_ yang jauh lebih besar dari
// wajar, membuat predictive stop mematikan motor JAUH lebih awal dari
// seharusnya (severe undershoot).
//
// GRIND_MAX_PREDICTIVE_LATENCY_MS meng-clamp grindLatencyMs_ SEBELUM
// dipakai ke perhitungan coastTimeMs (lihat evaluateGrindProgress()),
// TIDAK mengubah grindLatencyMs_ itu sendiri (nilai asli tetap
// tersimpan & dilaporkan apa adanya lewat getter/Serial log -- cuma
// nilai YANG DIPAKAI model yang dibatasi).
//
// Nilai 1500ms dipilih SEBAGAI TITIK AWAL KONSERVATIF, BUKAN angka
// final -- kedua audit sepakat menolak klaim "800ms" sebelumnya karena
// tidak berdasar data grinder aktual. 1500ms dipilih sebagai kompromi:
// jauh di atas GRIND_LATENCY_CONFIRMATION_MS (500ms, waktu MINIMUM
// yang realistis untuk flow onset normal), tapi jauh di bawah
// GRIND_STALL_TIMEOUT_MS (5000ms, batas dimana STALL abort sudah
// terpicu duluan) -- memberi ruang untuk variasi onset yang wajar
// (grind size berbeda, dst) tanpa membiarkan anomali ekstrem ikut
// menggerakkan model. WAJIB dikalibrasi ulang dari data grind_latency_ms
// aktual di README setelah beberapa puluh trial fisik -- lihat
// prosedur kalibrasi GRIND_LATENCY_TO_COAST_RATIO, angka ini termasuk
// yang perlu direvisi di siklus kalibrasi yang sama.
#define GRIND_MAX_PREDICTIVE_LATENCY_MS 1500UL

// GRIND_FLOW_CALC_DELAY_MS -- DITAMBAHKAN (ditemukan lewat perbandingan
// eksplisit dengan referensi upstream jaapp/smart-grind-by-weight,
// weight_grind_strategy.cpp: run_predictive_phase()). Upstream
// SENGAJA menunggu flow_rate_calc_window_ms=1500 SETELAH flow start
// confirmed sebelum motor_stop_target_weight mulai diperbarui dari
// flow rate real-time -- flow rate di awal grinding (motor baru
// mulai, kopi baru mulai jatuh) belum "settle", masih ada transien.
// Adaptasi project ini SEBELUMNYA TIDAK menyalin jeda ini (kemungkinan
// terlewat, bukan keputusan sadar) -- motorStopTargetWeightG_ langsung
// di-update tiap sample sejak flowStartConfirmed_, termasuk dari
// sample-sample awal yang belum settle.
//
// KONFIRMASI EMPIRIS (testing fisik bareng Wahyu): grind target 5g
// (durasi pendek, motor kemungkinan berhenti SEBELUM efek transien
// awal signifikan) hasilnya akurat (+0.09g), TAPI grind target 18g
// (dose harian Wahyu, durasi ~18s, CUKUP lama untuk transien awal ikut
// memengaruhi kalkulasi) overshoot +0.45g. Pola ini konsisten dengan
// hipotesis: motorStopTargetWeightG_ tercemar flow rate belum-settle
// di awal sesi grind yang lebih panjang.
//
// Aman untuk grind pendek: kalau motor berhenti SEBELUM delay ini
// terlewat, motorStopTargetWeightG_ TETAP terisi dari nilai AWAL
// (dihitung saat flow pertama confirmed di evaluateFlowStartConfirmation(),
// BUKAN 0/kosong) -- grind pendek tidak kehilangan prediksi, cuma tidak
// sempat "upgrade" ke flow rate yang lebih settle.
#define GRIND_FLOW_CALC_DELAY_MS         1500UL   // SAMA PERSIS dengan upstream flow_rate_calc_window_ms

// Stall detection -- motor ON tapi flow tidak muncul (beans habis,
// jalur macet, dst). Grace period dulu supaya spin-up motor tidak
// salah kena deteksi stall.
#define GRIND_MOTOR_STARTUP_GRACE_MS   1000
#define GRIND_STALL_TIMEOUT_MS         5000
// Batas umur sample berat terakhir SAAT MOTOR ON. Lewat batas ini (HX711 macet/
// kabel goyang) motor dimatikan & grind ABORT. Trace nyata menunjukkan jeda sample
// diterima s/d ~1,3 dtk itu normal (filter menolak lonjakan) -- 1000ms memicu abort
// palsu (grind #110, v2.5). 2500ms = maks ~4g kelebihan pada ~1,7 g/s.
#define GRIND_SAMPLE_STALE_ABORT_MS    2500
// Batas tunggu timbangan stabil sebelum motor ON. Dulu memakai settle_ms (500)
// yang selalu kalah dari syarat stabil 500ms -> gerbang stabil tidak pernah berlaku.
#define GRIND_WAIT_STABLE_TIMEOUT_MS   3000

// Hard overshoot -- BEDA dari GRIND_ACCURACY_TOLERANCE_G (yang soal
// presisi/kualitas hasil). Ini sanity/safety boundary untuk kondisi
// abnormal (sensor error, pulse runaway, dst) -- bukan target akurasi.
#define GRIND_HARD_OVERSHOOT_G         2.0f

// Pulse correction -- stepped fixed duration berdasarkan error aktual
// (P95 flow dihapus sejak v1.0.42: flow saat pulse tidak identik
// dengan flow saat grinding normal karena burr mulai dari diam).
// Feedback berat aktual setelah tiap pulse lebih andal dari prediksi.
//   error > 0.5g  → 100ms
//   error > 0.3g  → 60ms
//   error ≤ 0.3g  → 40ms
// GRIND_MIN_PULSE_DURATION_MS masih dipakai sebagai safety floor.
// GRIND_MAX_PULSE_DURATION_MS = 100ms (turun dari 250ms).
#define GRIND_MIN_PULSE_DURATION_MS    30.0f
#define GRIND_MAX_PULSE_DURATION_MS    100.0f

// ------------------------------------------------------------
// POST_PURGE -- BARU, disepakati eksplisit setelah observasi: sisa
// kopi di chute bisa terdorong jatuh SELAMA proses grinding sendiri
// (bukan cuma menempel diam nunggu sesi berikutnya). Alur: setelah
// WAIT_SETTLE (predictive-stop + settle), SEBELUM cek target/mulai
// pulse correction, motor digetarkan dengan pulsa PENDEK beberapa
// kali (durasi TETAP, BUKAN proporsional error seperti pulse
// correction biasa -- tujuannya cuma merontokkan sisa yang menempel,
// bukan menambah dosis terarah), untuk merontokkan sisa yang mungkin
// masih tertahan tepat sebelum motor berhenti. Berat DIBACA ULANG
// setelah semua pulsa purge selesai -- keputusan target (sukses/
// overshoot/undershoot -> pulse correction) BARU dilakukan setelah
// itu, supaya angka yang dipakai keputusan sudah benar-benar final
// (tidak akan berubah sendiri lagi kalau ditunggu/digetarkan).
//
// PRE_PURGE (versi "sebelum grind mulai") SEMPAT DIPERTIMBANGKAN
// tapi DIHAPUS dari rencana -- sisa chute toh ikut terdorong jatuh
// dengan sendirinya begitu GRINDING dimulai (jadi tidak perlu state
// terpisah sebelum grinding), lihat riwayat diskusi.
//
// Durasi & jeda pulsa purge HARDCODE dulu (bukan setting UI) --
// keputusan eksplisit untuk versi pertama fitur ini, supaya tidak
// terlalu banyak parameter baru sekaligus. Kalau nanti terbukti perlu
// disetel halus setelah dicoba, baru dipertimbangkan jadi setting.
#define GRIND_PURGE_PULSE_DURATION_MS  80UL     // jauh lebih pendek dari pulsa koreksi normal (30-250ms) -- tujuannya cuma getar, bukan menggiling/menambah dosis signifikan
#define GRIND_PURGE_PULSE_GAP_MS       150UL    // jeda antar pulsa purge, cukup untuk motor benar-benar berhenti sebelum nyala lagi
#define GRIND_POST_PURGE_PULSE_COUNT_DEFAULT  2 // default jumlah pulsa purge per sesi -- BISA diatur lewat UI Settings (beda dari durasi/jeda di atas yang hardcode)

// Safety timeout keseluruhan -- dihitung sejak command grind
// DITERIMA (bukan sejak motor ON), mencakup seluruh alur termasuk
// pulse correction. Nilai awal generous, dipersempit setelah lihat
// data durasi grind aktual.
#define GRIND_MAX_DURATION_MS          60000UL

