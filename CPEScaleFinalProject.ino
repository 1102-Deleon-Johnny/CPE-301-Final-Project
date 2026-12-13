// CPE 301.1001 - Final Project Part 3
// Automatic Calorie Calculator & Smart Scale
// Team Members: Gavin Martins, Johnny de Leon

#include <Wire.h>
#include <LiquidCrystal.h>
#include <RTClib.h>

LiquidCrystal lcd(12, 11, 5, 4, 6, 7);
RTC_DS1307 rtc; 

enum State { OFF, IDLE, ACTIVE, ERROR };

volatile int state = OFF;
volatile bool startFlag = false;

const unsigned long DISPLAY_MS = 1000UL;
unsigned long tMinute = 0, tPoll = 0, tOff = 0, tReset = 0, tKey = 0;

bool calcMode = false, typing = false, buzzerOn = false;
float rawWt = 0, tareWt = 0, netWt = 0, manualWt = 0, kcalPerG = 0, totalCal = 0;
int scaleFails = 0;
int targetCal = 200, entry = 0;
char prevKey = 0;

const char KEYS[4][4] = {
  {'1', '2', '3', 'A'},
  {'4', '5', '6', 'B'},
  {'7', '8', '9', 'C'},
  {'*', '0', '#', 'D'}
};

void U0init(unsigned long baud) {
  UCSR0A = 0x20;
  UCSR0B = 0x18;
  UCSR0C = 0x06;
  UBRR0  = (16000000UL / 16 / baud) - 1;
}

void U0putstr(const char* s) {
  while (*s) {
    while (!(UCSR0A & (1 << UDRE0)));
    UDR0 = *s++;
  }
}

uint32_t bootEpoch = 0;

void logMsg(const char* msg) {
  DateTime now(bootEpoch + (millis() / 1000UL));
  char buf[80];
  snprintf(buf, sizeof(buf), "%02d:%02d:%02d - %s\r\n",
           now.hour(), now.minute(), now.second(), msg);
  U0putstr(buf);
}

  char buf[80];
  snprintf(buf, sizeof(buf), "%02d:%02d:%02d - %s\r\n",
           now.hour(), now.minute(), now.second(), msg);
  U0putstr(buf);
}

void logReading() {
  char buf[64];
  long w = (long)((calcMode ? manualWt : netWt) * 10);
  int k = (int)(kcalPerG * 10);
  snprintf(buf, sizeof(buf), "Wt:%ld.%ldg %d.%dc/g Cal:%d/%d",
           w / 10, w % 10, k / 10, k % 10, (int)totalCal, targetCal);
  logMsg(buf);
}

void adcInit() {
  ADCSRA = (1 << ADEN) | (1 << ADPS2) | (1 << ADPS1) | (1 << ADPS0);
  ADCSRB = 0x00;
  ADMUX  = (1 << REFS0);
}

unsigned int adcRead(unsigned char ch) {
  ADMUX = (ADMUX & 0xE0) | (ch & 0x07);
  ADCSRB &= ~(1 << MUX5);
  ADCSRA |= (1 << ADSC);
  while (ADCSRA & (1 << ADSC));
  return ADC;
}

void setOutputs(int s) {
  PORTA = (PORTA & ~0x0F) | (1 << s);
  bool wantBuzzer = (s == ACTIVE);
  if (wantBuzzer != buzzerOn) {
    if (wantBuzzer) PORTA |= (1 << 4);
    else            PORTA &= ~(1 << 4);
    buzzerOn = wantBuzzer;
    logMsg(buzzerOn ? "Buzzer ON" : "Buzzer OFF");
  }
}

bool readScale(float* out) {
  Wire.beginTransmission(0x26);
  Wire.write(0x10);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((uint8_t)0x26, (uint8_t)4) != 4) return false;

  uint8_t b[4];
  for (int i = 0; i < 4; i++) b[i] = Wire.read();
  memcpy(out, b, 4);
  return !isnan(*out) && *out <= 5000.0f && *out >= -5000.0f;
}

char getKey() {
  char k = 0;
  for (int r = 0; r < 4 && !k; r++) {
    PORTL = 0xFF & ~(1 << r);
    for (volatile int i = 0; i < 40; i++);
    uint8_t cols = (PINL >> 4) & 0x0F;
    for (int c = 0; c < 4; c++) {
      if (!(cols & (1 << c))) { k = KEYS[r][c]; break; }
    }
  }
  PORTL = 0xFF;

  if (k && k != prevKey && millis() - tKey > 180) {
    tKey = millis();
    prevKey = k;
    return k;
  }
  if (!k) prevKey = 0;
  return 0;
}

void updateLCD() {
  lcd.clear();
  if (state == OFF) {
    lcd.print("System OFF");
    return;
  }
  if (state == ERROR) {
    lcd.print("ERROR:");
    lcd.setCursor(0, 1);
    lcd.print("Sensor Fault");
    return;
  }

  lcd.print(state == IDLE ? "IDLE " : "ACTV ");
  lcd.print(calcMode ? "CA " : "SC ");
  lcd.print(calcMode ? manualWt : netWt, 1);
  lcd.print("g");

  lcd.setCursor(0, 1);
  if (typing) {
    lcd.print("In:"); lcd.print(entry); lcd.print(" A:Set D:Clr");
  } else {
    lcd.print((int)totalCal); lcd.print("/"); lcd.print(targetCal);
    lcd.print("c "); lcd.print(kcalPerG, 1); lcd.print("c/g");
  }
}

void setState(int next, const char* msg) {
  state = next;
  setOutputs(next);
  logMsg(msg);
  updateLCD();
  tMinute = millis();
}

void startISR() {
  if (state == OFF) startFlag = true;
}

void setup() {
  U0init(9600);
  adcInit();

  DDRA |= 0x1F;  PORTA &= ~0x1F;
  DDRE &= ~(1 << 4); PORTE |= (1 << 4);
  DDRC &= ~0xC0; PORTC |= 0xC0;
  DDRL  = 0x0F;  PORTL  = 0xFF;

  attachInterrupt(digitalPinToInterrupt(2), startISR, FALLING);

  Wire.begin();
  Wire.setClock(50000);
  Wire.setWireTimeout(3000, true);

  lcd.begin(16, 2);
  if (rtc.begin() && !rtc.isrunning()) {
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
  }
  bootEpoch = rtc.now().unixtime();
  setState(OFF, "System Boot -> OFF");
}

void loop() {
  unsigned long now = millis();

  if (startFlag) {
    startFlag = false;
    if (state == OFF) {
      lcd.begin(16, 2);
      setState(IDLE, "IDLE entered (ON)");
    }
  }

  if (!(PINC & (1 << 7)) && now - tOff > 250) {
    tOff = now;
    if (state != OFF) {
      typing = false; entry = 0;
      setState(OFF, "OFF entered");
    }
  }

  if (!(PINC & (1 << 6)) && now - tReset > 250) {
    tReset = now;
    if (state != OFF) {
      lcd.begin(16, 2);
      tareWt = rawWt; manualWt = 0; totalCal = 0; targetCal = 200;
      entry = 0; typing = false; calcMode = false;
      setState(IDLE, "RESET -> IDLE");
    }
  }

  if (state == OFF || state == ERROR) return;

  char k = getKey();
  if (k) {
    if (k >= '0' && k <= '9') {
      typing = true;
      if (entry < 1000) entry = entry * 10 + (k - '0');
    } else if (k == 'A') {
      if (typing && entry > 0) { targetCal = entry; logMsg("Target Updated"); }
      entry = 0; typing = false;
    } else if (k == 'B') {
      if (typing && calcMode) { manualWt = entry; logMsg("Manual Wt Set"); }
      else { calcMode = !calcMode; logMsg(calcMode ? "Calc Mode" : "Scale Mode"); }
      entry = 0; typing = false;
    } else if (k == 'C') {
      tareWt = rawWt; netWt = 0; logMsg("Scale Tared");
    } else if (k == 'D') {
      entry = 0; typing = false;
    }
    updateLCD();
  }

  if (now - tPoll >= 250) {
    tPoll = now;

    unsigned int pot = adcRead(0);
    if (pot <= 5 || pot >= 1018) {
      setState(ERROR, "ERROR: Potentiometer fault");
      return;
    }
    if (pot < 10) pot = 10;
    if (pot > 1010) pot = 1010;
    kcalPerG = ((pot - 10) / 1000.0f) * 9.0f;

    float wt = 0;

if (!readScale(&wt)) {
  scaleFails++;
  if (scaleFails >= 3) {
    scaleFails = 0;
    setState(ERROR, "ERROR: Scale fault");
  }
  return;
}
scaleFails = 0;
    rawWt = wt;
    netWt = rawWt - tareWt;
    if (netWt < 0) netWt = 0;

    totalCal = (calcMode ? manualWt : netWt) * kcalPerG;

    if (state == IDLE && totalCal >= targetCal) {
      setState(ACTIVE, "ACTIVE entered (Limit Reached)");
    } else if (state == ACTIVE && totalCal < targetCal) {
      setState(IDLE, "IDLE entered (Below Limit)");
    }
  }

  if (now - tMinute >= DISPLAY_MS) {
    tMinute = now;
    updateLCD();
    logReading();
  }
}