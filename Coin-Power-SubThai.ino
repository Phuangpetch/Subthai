#include <Wire.h>                     // ไลบรารีสื่อสาร I2C
#include <LiquidCrystal_I2C.h>        // ไลบรารีจอ LCD แบบ I2C

// ===== Hardware config =====
#define COIN_PIN        2             // ขารับสัญญาณพัลส์จากเครื่องหยอดเหรียญ (interrupt)
#define BUTTON_PIN      4             // ปุ่มกด Start / Pause (INPUT_PULLUP)
#define RELAY_PIN       11            // รีเลย์ควบคุมโหลด (Active LOW)

#define SERIAL_BAUD     115200        // ความเร็ว Serial Monitor

#define LCD_ADDR        0x27          // Address ของจอ LCD
#define LCD_COLS        16            // จำนวนคอลัมน์จอ LCD
#define LCD_ROWS        2             // จำนวนแถวจอ LCD

// Uno I2C pins
#define I2C_SDA_PIN     A4            // ขา SDA ของ I2C (Arduino Uno)
#define I2C_SCL_PIN     A5            // ขา SCL ของ I2C (Arduino Uno)

// ===== Coin pulse finalize =====
#define COIN_WINDOW_MS         1200   // เวลารอพิจารณาว่าพัลส์เหรียญจบแล้วหรือยัง
#define COIN_DEBOUNCE_US       2000   // กันสัญญาณเด้งระดับไมโครวินาที

// ===== Anti-noise (IMPORTANT) =====
#define COIN_FINALIZE_LOCKOUT_MS     400   // หน่วงหลังประมวลผลเหรียญ ป้องกันนับซ้ำ

#define MIN_PULSE_GAP_US             3500  // ระยะห่างพัลส์ขั้นต่ำ
#define MIN_TRAIN_MS                 25    // ความยาวชุดพัลส์ต่ำสุด
#define MAX_TRAIN_MS                 2500  // ความยาวชุดพัลส์สูงสุด

// ===== Block coin for 5s after button press =====
#define IGNORE_COIN_AFTER_BUTTON_MS  5000UL // กดปุ่มแล้วไม่รับเหรียญ 5 วินาที

// ===== Button debounce =====
#define BTN_DEBOUNCE_MS       60      // กันปุ่มเด้ง

// ===== Timing =====
#define ONE_BAHT_SEC          60UL    // 1 บาท = 60 วินาที

// ===== LCD/I2C robustness =====
#define LCD_REINIT_EVERY_MS   60000UL // รีเซ็ต LCD ทุก 60 วินาที
#define I2C_RECOVER_PULSES    9       // จำนวน pulse กู้ I2C
#define I2C_PULSE_DELAY_US    5       // หน่วง pulse I2C

// ===== NEW: Wire timeout + probe throttling =====
#define WIRE_TIMEOUT_US       25000UL // timeout I2C 25ms
#define I2C_PROBE_EVERY_MS    500UL   // ตรวจ LCD ทุก 0.5 วินาที

LiquidCrystal_I2C lcd(LCD_ADDR, LCD_COLS, LCD_ROWS); // สร้างอ็อบเจกต์ LCD

// ===== Coin pulse capture =====
volatile uint16_t g_pulseCount = 0;          // นับจำนวนพัลส์เหรียญ
volatile unsigned long g_lastPulseUs = 0;    // เวลา pulse ล่าสุด (us)
volatile unsigned long g_lastPulseMs = 0;    // เวลา pulse ล่าสุด (ms)
volatile unsigned long g_firstPulseMs = 0;   // เวลา pulse แรก

volatile unsigned long g_ignoreCoinUntilMs = 0; // เวลาหยุดรับเหรียญชั่วคราว

// ===== Credit / Countdown =====
unsigned long creditSec = 0;       // เครดิตสะสม (วินาที)
unsigned long remainingSec = 0;    // เวลาที่เหลือ
bool isRunning = false;            // สถานะกำลังทำงาน
bool isPaused  = false;            // สถานะหยุดชั่วคราว
unsigned long lastTickMs = 0;      // เวลา tick ล่าสุด

// ===== Button state =====
bool btnStable = HIGH;             // สถานะปุ่มนิ่ง
bool btnLastReading = HIGH;        // ค่าปุ่มครั้งก่อน
unsigned long btnLastChangeMs = 0; // เวลาที่ปุ่มเปลี่ยน

// ===== Last coin info =====
int lastCoin = 0;                  // เหรียญล่าสุด
int lastPulses = 0;               // จำนวนพัลส์ล่าสุด

// ===== LCD line cache =====
char lastLine0[LCD_COLS + 1] = ""; // เก็บข้อความแถวบน
char lastLine1[LCD_COLS + 1] = ""; // เก็บข้อความแถวล่าง

// LCD watchdog
unsigned long lastLcdReinitMs = 0; // เวลาที่รี init LCD ล่าสุด

// Coin finalize lockout
unsigned long coinFinalizeIgnoreUntilMs = 0; // กันนับเหรียญซ้ำ

// ===== NEW: I2C probe cache =====
unsigned long lastI2cProbeMs = 0;  // เวลา probe I2C ล่าสุด
bool lcdOkCached = true;           // สถานะ LCD ล่าสุด

void onCoinPulse();                // ประกาศฟังก์ชัน ISR

// ---------- Helpers ----------
void formatMMSS(unsigned long sec, char* out, size_t outLen) {
  unsigned long mm = sec / 60UL;   // แปลงเป็นนาที
  unsigned long ss = sec % 60UL;   // แปลงเป็นวินาที
  snprintf(out, outLen, "%02lu:%02lu", mm, ss); // จัดรูปแบบ MM:SS
}

void makeCentered(char* out16, const char* text) {
  int len = (int)strlen(text);     // ความยาวข้อความ
  if (len > LCD_COLS) len = LCD_COLS; // ตัดไม่ให้เกินจอ

  for (int i = 0; i < LCD_COLS; i++) out16[i] = ' '; // เติมช่องว่าง
  out16[LCD_COLS] = '\0';           // ปิด string

  int start = (LCD_COLS - len) / 2; // คำนวณตำแหน่งกึ่งกลาง
  for (int i = 0; i < len; i++) out16[start + i] = text[i]; // ใส่ข้อความ
}

void lcdWriteLineIfChanged(uint8_t row, const char* newLine16) {
  char* cache = (row == 0) ? lastLine0 : lastLine1; // เลือก cache
  if (strncmp(cache, newLine16, LCD_COLS) == 0) return; // ถ้าเหมือนเดิมไม่เขียน

  strncpy(cache, newLine16, LCD_COLS); // เก็บข้อความใหม่
  cache[LCD_COLS] = '\0';              // ปิด string

  lcd.setCursor(0, row);               // ตั้ง cursor
  lcd.print(cache);                    // แสดงผล
}

int coinFromPulses(int p) {
  if (p == 10) return 10;   // 10 พัลส์ = 10 บาท
  if (p == 5)  return 5;    // 5 พัลส์ = 5 บาท
  if (p == 2)  return 2;    // 2 พัลส์ = 2 บาท
  if (p == 1)  return 1;    // 1 พัลส์ = 1 บาท
  return 0;                // อื่น ๆ ไม่รับ
}

unsigned long secFromCoin(int coin) {
  if (coin <= 0) return 0;            // ถ้าเหรียญไม่ถูกต้อง
  return (unsigned long)coin * ONE_BAHT_SEC; // แปลงเป็นวินาที
}

void relayUpdate() {
  bool wantOn = (isRunning && !isPaused && remainingSec > 0); // เงื่อนไขเปิดรีเลย์
  digitalWrite(RELAY_PIN, wantOn ? LOW : HIGH);               // Active LOW
}
