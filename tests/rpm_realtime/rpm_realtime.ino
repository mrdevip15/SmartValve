/**
 * ============================================================
 *  RPM SENSOR - REAL-TIME DEBUG  (metode PERIODE / antar-pulsa)
 *  Board  : Arduino Uno / Nano
 *  Sensor : FC-03 IR Speed Sensor  ->  D0 ke pin D2 (INT0)
 *  LCD    : I2C 0x27 16x2
 * ============================================================
 *
 *  KENAPA METODE PERIODE?
 *  Kode lama menghitung jumlah pulsa per 1 detik (moving average).
 *  Stabil, tapi TELAT bereaksi sampai ~1 detik dan kasar di RPM rendah.
 *
 *  Metode ini mengukur SELANG WAKTU antar pulsa (periode, dalam us).
 *  Setiap 1 pulsa langsung menghasilkan 1 nilai RPM baru => real-time.
 *  Lalu dihaluskan pakai EWMA (filter ringan) supaya tidak jitter,
 *  tapi tetap responsif (time-constant ~150 ms).
 *
 *  RUMUS:
 *      RPM = 60.000.000 / (periode_us * PPR)
 *      ( 60.000.000 us = 1 menit ;  periode_us * PPR = us per 1 putaran )
 *
 *  FC-03:
 *      - D0 = output digital (sudah bersih dari komparator LM393).
 *      - 1 slot piringan lewat = 1 pulsa (hitung edge FALLING).
 *      - PPR = JUMLAH SLOT/LUBANG di piringan encoder (hitung manual!).
 *        Piringan FC-03 standar biasanya 20 slot -> PPR 20.
 *
 *  OUTPUT SERIAL (TAB-separated, 10 Hz) -- copy & kirim ke Claude:
 *      ms   rawP   periodUs   rpmInst   rpmSmooth   dP   noise   IR
 *
 *  PERINTAH SERIAL (ketik 1 huruf lalu Enter):
 *      r = reset semua counter (untuk tes hitung PPR / 1 putaran)
 *      s = cetak ringkasan statistik (min/max periode, total noise)
 *      h = bantuan
 * ============================================================
 */

#include <Arduino.h>
#include <LiquidCrystal_I2C.h>

// ==================== KONFIGURASI (tuning di sini) ====================
#define IR_SENSOR_PIN 2  // FC-03 D0 -> D2 (INT0)
#define INDICATOR_LED 13 // LED bawaan, toggle tiap pulsa
#define RPM_PPR 1        // <-- JUMLAH SLOT piringan FC-03 (hitung!)
#define MIN_PULSE_US                                                           \
  250UL // Debounce/noise: pulsa lebih cepat dari ini ditolak
        //   batas RPM atas = 60e6/(MIN_PULSE_US*PPR)
        //   PPR20 -> ~12000 RPM ; PPR1 -> sangat tinggi
#define RPM_TIMEOUT_US 1000000UL // Tidak ada pulsa selama 1 dtk -> RPM = 0
#define EWMA_ALPHA 0.30f // 0..1  kecil=halus/lambat, besar=responsif/jitter
#define UPDATE_INTERVAL_MS 50UL // Cadence hitung & smoothing (20 Hz)
#define PRINT_INTERVAL_MS 100UL // Cadence cetak serial (10 Hz)
#define LCD_INTERVAL_MS 200UL   // Cadence update LCD (5 Hz)

LiquidCrystal_I2C lcd(0x27, 16, 2);

// ==================== STATE ISR (volatile) ====================
volatile uint32_t pulseCount = 0;   // pulsa kumulatif (untuk hitung PPR)
volatile uint32_t lastPeriodUs = 0; // periode pulsa terakhir (us)
volatile uint32_t lastPulseUs = 0;  // timestamp micros() pulsa terakhir
volatile uint32_t noiseCount = 0; // pulsa ditolak debounce (indikator gangguan)
volatile uint32_t minPeriodUs =
    0xFFFFFFFFUL;                  // periode tersingkat (=RPM tertinggi)
volatile uint32_t maxPeriodUs = 0; // periode terpanjang

// ==================== STATE LOOP ====================
float rpmSmooth = 0.0f;
uint32_t rpmInst = 0;
uint32_t lastUpdate = 0;
uint32_t lastPrint = 0;
uint32_t lastLcd = 0;
uint32_t lastRawForDp = 0;

// ----------------------------------------------------------------
// ISR: dipanggil tiap edge FALLING dari FC-03 D0.
// micros() diambil PALING AWAL supaya pengukuran waktu akurat,
// LED & housekeeping dilakukan setelahnya.
// ----------------------------------------------------------------
void onPulse() {
  uint32_t now = micros();
  uint32_t dt =
      now - lastPulseUs;   // unsigned -> aman terhadap overflow micros()
  if (dt < MIN_PULSE_US) { // datang terlalu cepat => anggap noise
    noiseCount++;
    return;
  }
  lastPeriodUs = dt;
  lastPulseUs = now;
  pulseCount++;
  if (dt < minPeriodUs)
    minPeriodUs = dt;
  if (dt > maxPeriodUs)
    maxPeriodUs = dt;
  digitalWrite(INDICATOR_LED, !digitalRead(INDICATOR_LED));
}

// ----------------------------------------------------------------
// Hitung RPM instan dari periode terakhir + cek timeout (mesin berhenti).
// ----------------------------------------------------------------
void computeInstant() {
  noInterrupts();
  uint32_t period = lastPeriodUs;
  uint32_t tLast = lastPulseUs;
  interrupts();

  uint32_t age = micros() - tLast; // sudah berapa lama sejak pulsa terakhir
  if (period == 0 || age > RPM_TIMEOUT_US) {
    rpmInst = 0;
  } else {
    rpmInst = 60000000UL / (period * (uint32_t)RPM_PPR);
  }
}

void printHelp() {
  Serial.println(F("# --- BANTUAN ---"));
  Serial.println(F("# r = reset counter (tes PPR/1 putaran)"));
  Serial.println(F("# s = cetak statistik min/max periode + noise"));
  Serial.println(F("# h = bantuan ini"));
  Serial.println(
      F("# Kolom: ms  rawP  periodUs  rpmInst  rpmSmooth  dP  noise  IR"));
}

void printStats() {
  noInterrupts();
  uint32_t raw = pulseCount, ns = noiseCount, mn = minPeriodUs,
           mx = maxPeriodUs;
  interrupts();
  Serial.print(F("# STATS rawP="));
  Serial.print(raw);
  Serial.print(F(" noise="));
  Serial.print(ns);
  Serial.print(F(" minPeriodUs="));
  Serial.print(mn == 0xFFFFFFFFUL ? 0 : mn);
  Serial.print(F(" maxPeriodUs="));
  Serial.print(mx);
  if (mn != 0xFFFFFFFFUL && mn > 0) {
    Serial.print(F(" -> rpmMaxSeen="));
    Serial.print(60000000UL / (mn * (uint32_t)RPM_PPR));
  }
  Serial.println();
}

void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'r' || c == 'R') {
      noInterrupts();
      pulseCount = 0;
      noiseCount = 0;
      minPeriodUs = 0xFFFFFFFFUL;
      maxPeriodUs = 0;
      interrupts();
      lastRawForDp = 0;
      Serial.println(F("# RESET counters"));
    } else if (c == 's' || c == 'S') {
      printStats();
    } else if (c == 'h' || c == 'H' || c == '?') {
      printHelp();
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(IR_SENSOR_PIN, INPUT_PULLUP); // FC-03 D0 push/pull; pull-up aman
  pinMode(INDICATOR_LED, OUTPUT);
  attachInterrupt(digitalPinToInterrupt(IR_SENSOR_PIN), onPulse, FALLING);

  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.print(F("RPM Realtime"));
  lcd.setCursor(0, 1);
  lcd.print(F("PPR="));
  lcd.print(RPM_PPR);

  Serial.println(F("# ================================"));
  Serial.println(F("# RPM REAL-TIME DEBUG (period method)"));
  Serial.print(F("# PPR="));
  Serial.print(RPM_PPR);
  Serial.print(F(" alpha="));
  Serial.print(EWMA_ALPHA);
  Serial.print(F(" minPulseUs="));
  Serial.print(MIN_PULSE_US);
  Serial.print(F(" timeoutUs="));
  Serial.println(RPM_TIMEOUT_US);
  Serial.println(F("# cmd: r=reset s=stats h=help"));
  Serial.println(F("ms\trawP\tperiodUs\trpmInst\trpmSmooth\tdP\tnoise\tIR"));

  uint32_t t = millis();
  lastUpdate = t;
  lastPrint = t;
  lastLcd = t;
}

void loop() {
  handleSerial();
  uint32_t now = millis();

  // --- Hitung + smoothing EWMA pada cadence tetap ---
  if (now - lastUpdate >= UPDATE_INTERVAL_MS) {
    lastUpdate = now;
    computeInstant();
    rpmSmooth += EWMA_ALPHA * ((float)rpmInst - rpmSmooth);
  }

  // --- Cetak data debug (10 Hz, format TAB) ---
  if (now - lastPrint >= PRINT_INTERVAL_MS) {
    lastPrint = now;

    noInterrupts();
    uint32_t raw = pulseCount, period = lastPeriodUs, noise = noiseCount;
    interrupts();

    uint32_t dP =
        raw - lastRawForDp; // pulsa dalam interval cetak terakhir (~100ms)
    lastRawForDp = raw;
    bool ir = digitalRead(IR_SENSOR_PIN);

    Serial.print(now);
    Serial.print('\t');
    Serial.print(raw);
    Serial.print('\t');
    Serial.print(period);
    Serial.print('\t');
    Serial.print(rpmInst);
    Serial.print('\t');
    Serial.print((uint32_t)(rpmSmooth + 0.5f));
    Serial.print('\t');
    Serial.print(dP);
    Serial.print('\t');
    Serial.print(noise);
    Serial.print('\t');
    Serial.println(ir ? 'H' : 'L');
  }

  // --- Update LCD ---
  if (now - lastLcd >= LCD_INTERVAL_MS) {
    lastLcd = now;
    bool ir = digitalRead(IR_SENSOR_PIN);

    char r0[17];
    snprintf(r0, sizeof(r0), "RPM:%-6lu IR:%c",
             (unsigned long)(rpmSmooth + 0.5f), ir ? 'H' : 'L');
    lcd.setCursor(0, 0);
    lcd.print(r0);

    noInterrupts();
    uint32_t noise = noiseCount;
    interrupts();
    char r1[17];
    snprintf(r1, sizeof(r1), "i:%-6lu n:%-4lu", (unsigned long)rpmInst,
             (unsigned long)noise);
    lcd.setCursor(0, 1);
    lcd.print(r1);
  }
}
