/*
 * ============================================================
 * HE THONG BAO CHAY + RFID + WIFI PORTAL + GOOGLE SHEETS + BLYNK
 * ESP32-S3
 *
 * Ghep:
 *  - Bao_chay_rfid.ino:
 *      + Phat hien LUA/KHOI
 *      + Bom khi co lua
 *      + Quat khi co khoi
 *      + Coi bao dong
 *      + LED vang/do nhap nhay
 *      + LCD hien thi
 *      + RFID dem so nguoi trong khu vuc
 *
 *  - baochaycaitien.ino:
 *      + WiFi
 *      + Doc danh sach hoc sinh tu Google Sheets
 *      + Ghi lich su VAO/RA len Google Sheets
 *
 * LUU Y:
 *  - Relay dang dung logic LOW = BAT, HIGH = TAT.
 *  - Cam bien lua va MQ-2 dang dung logic LOW = PHAT HIEN.
 *  - RFID: quet lan dau = VAO (+1), quet lai = RA (-1).
 *  - RFID la du lieu "nguoi dang co mat gan nhat", khong phai
 *    co che dem nguoi thoat nan trong luc chay.
 * ============================================================
 */

// Phai khai bao truoc moi #include de Arduino tu tao prototype ham khong bi loi.
enum AlarmState {
  SAFE,
  SMOKE,
  FIRE,
  FIRE_SMOKE
};

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <SPI.h>
#include <MFRC522.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ESP32Servo.h>  // Thu vien dieu khien servo tren ESP32-S3
#include "wifiConfig.h"  // Portal cấu hình Wi-Fi; SSID/mật khẩu được lưu trong EEPROM

// ================= FIREBASE CLIENT =================
// Phai khai bao cac tinh nang truoc khi include FirebaseClient.
#define ENABLE_USER_AUTH
#define ENABLE_DATABASE
#include <WiFiClientSecure.h>
#include <FirebaseClient.h>
#include "firebase_config.h"

// ============================================================
// BLYNK - THAY 3 GIA TRI DUOI DAY BANG THONG TIN TEMPLATE/DEVICE
// Khong chia se Auth Token cong khai.
// ============================================================
#define BLYNK_TEMPLATE_ID   "TMPL6foeWqfFK"
#define BLYNK_TEMPLATE_NAME "hethongbaochay"
// LUU Y BAO MAT: Auth Token da xuat hien trong tep chia se; nen tao lai token
// trong Blynk Console va thay token moi truoc khi dua he thong vao su dung.
#define BLYNK_AUTH_TOKEN    "mfUg5yMhNPSNCfGJG81zC_i8HyS52Uly"
#define BLYNK_PRINT Serial
#include <BlynkSimpleEsp32.h>

BlynkTimer blynkTimer;

// ============================================================
// FIREBASE - KET NOI SONG SONG VOI BLYNK/GOOGLE SHEETS
// ============================================================
WiFiClientSecure firebaseSSL;
using FirebaseAsyncClient = AsyncClientClass;
FirebaseAsyncClient firebaseClient(firebaseSSL);

UserAuth firebaseAuth(
  FIREBASE_API_KEY,
  FIREBASE_USER_EMAIL,
  FIREBASE_USER_PASSWORD,
  3000
);

FirebaseApp firebaseApp;
RealtimeDatabase firebaseDB;

bool firebaseInitialized = false;
bool firebaseReady = false;
unsigned long lastFirebaseInitAttempt = 0;
const unsigned long FIREBASE_INIT_RETRY_MS = 10000UL;

// ============================================================
// DONG BO ESP32 <-> WEB (Firebase Realtime Database)
//   sensors/  : ESP32 ghi trang thai he thong (web chi doc)
//   control/  : Web ghi lenh dieu khien (ESP32 doc)
//   alerts/   : lich su canh bao (ESP32 push)
//   rfidLogs/ : lich su VAO/RA (ESP32 push)
// ============================================================
struct FbJob { bool busy = false; unsigned long since = 0; };
FbJob fbSensorJob, fbControlJob, fbAlertJob, fbRfidJob;
const unsigned long FB_SENSOR_INTERVAL_MS = 2000UL;  // gui dinh ky
const unsigned long FB_MIN_SEND_GAP_MS    = 400UL;   // gui ngay khi trang thai doi
const unsigned long FB_CONTROL_POLL_MS    = 700UL;   // hoi lenh tu web
const unsigned long FB_REQUEST_TIMEOUT_MS = 8000UL;
unsigned long fbSensorSentAt = 0, fbControlAskedAt = 0;
char fbLastSig[64] = "";
bool fbControlSeeded = false;
double fbLastControlSeq = 0;
int fbLastAlarmLogged = 0;  // 0 = SAFE
int fbPendingAlert = -1;
String fbPendingRfidJson = "";

String jsonEscape(String s) {
  s.replace("\\", "\\\\");
  s.replace("\"", "\\\"");
  return s;
}

void queueRfidLog(const String &name, const String &direction, int peopleCount) {
  fbPendingRfidJson = "{\"name\":\"" + jsonEscape(name) +
                      "\",\"direction\":\"" + direction +
                      "\",\"peopleInside\":" + String(peopleCount) +
                      ",\"time\":{\".sv\":\"timestamp\"}}";
}

// ============================================================
// 1. KHAI BAO CHAN ESP32-S3
// ============================================================

// Cam bien
#define FLAME_PIN       6
#define SMOKE_PIN       5  // Chan DO: phat hien khoi dang HIGH/LOW
#define GAS_ANALOG_PIN  4  // Chan AO MQ-2 noi vao ADC GPIO4 ESP32-S3

// Bao dong
#define BUZZER_PIN      7

// Relay
#define PUMP_PIN        15
#define FAN_PIN         16

// LED trang thai
// GPIO47: LED vang / canh bao khoi
// GPIO48: LED do / canh bao lua
#define LED_YELLOW_PIN  8
#define LED_RED_PIN     3

// LCD I2C
#define SDA_LCD         17
#define SCL_LCD         18

// RFID RC522 - hai dau doc dung chung bus SPI
// RFID1: SS = GPIO10; RFID2: SS = GPIO14
// Ca hai dung chung SCK/MISO/MOSI va RST.
#define SS_PIN_1        10
#define SS_PIN_2        14
#define RST_PIN          9
#define SCK_PIN         11
#define MISO_PIN        13
#define MOSI_PIN        12

// Nut chuyen VAO/RA (neu su dung)

// LED bao diem danh (neu su dung)

// CUA TU DONG - Servo dung GPIO2 theo yeu cau
// GPIO2 duoc danh rieng cho Servo, khong dung LED onboard tren chan nay.
#define SERVO_PIN          2
#define DOOR_OPEN_ANGLE   50
#define DOOR_CLOSE_ANGLE    165
#define SERVO_MIN_US       500
#define SERVO_MAX_US       2400

// ============================================================
// 2. CAU HINH LOGIC
// ============================================================

// Relay: LOW = BAT
#define RELAY_ON        LOW
#define RELAY_OFF       HIGH

// Cam bien: module thuong xuat LOW khi phat hien
#define FLAME_ACTIVE    LOW
#define SMOKE_ACTIVE    LOW

// Gioi han danh sach nguoi
#define MAX_STUDENTS    10

// Thoi gian
#define RFID_DEBOUNCE_MS       1500
#define SHEET_READ_INTERVAL_MS 10000  // thu lai moi 10 giay neu doc that bai

// Khi bao dong, neu tin hieu tro lai an toan lien tuc
// trong thoi gian nay thi tat canh bao.
#define ALARM_CLEAR_DELAY_MS   4500

// ============================================================
// 3. DOI TUONG
// ============================================================

LiquidCrystal_I2C lcd(0x27, 16, 2);
MFRC522 rfid1(SS_PIN_1, RST_PIN);
MFRC522 rfid2(SS_PIN_2, RST_PIN);
Servo doorServo;
bool doorOpen = false;  // Trang thai cua dang mo hay dong

// Mo cua bang RFID trong 5 giay (chi khi he thong an toan).
// Neu quet the them khi cua dang mo theo RFID, timer duoc gia han.
bool rfidDoorTimerActive = false;
// Khoa cua sau su co: RFID khong duoc phep thay doi trang thai cua.
// Chi lenh V12 tu Blynk khi da an toan moi giai khoa.
bool alarmDoorLock = false;
unsigned long rfidDoorOpenAt = 0;
const unsigned long RFID_DOOR_OPEN_MS = 5000UL;

// ============================================================
// 4. WIFI + GOOGLE SHEETS
// ============================================================
String Web_App_URL =
  "https://script.google.com/macros/s/"
  "AKfycbxRH_f1XdXbsM7Zvq-3HiAozvXWX6c1RFMGh3e3Fg7gRCJf2YqsCVSDvUVs0I0CCkLY1g/exec";
// ============================================================
// 5. DU LIEU HOC SINH
// ============================================================

struct Student {
  String id;
  char code[21];
  char name[50];
};

Student students[MAX_STUDENTS];
int studentCount = 0;

// runMode = 2: dung RFID de diem danh VAO/RA
int runMode = 2;

// UID dang o ben trong
String insideUIDs[MAX_STUDENTS];
int peopleInsideCount = 0;

// Trang thai nut VAO/RA
bool InOutState = 0; // 0 = VAO, 1 = RA

// Quan ly WiFi/Google
bool sheetLoaded = false;
unsigned long lastSheetReadAttempt = 0;

// ============================================================
// 6. TRANG THAI BAO CHAY
// ============================================================


AlarmState currentState = SAFE;
AlarmState lastState = (AlarmState)-1;

// Coi/LED nhap nhay khong dung delay
bool alarmOutputState = false;
unsigned long lastAlarmToggle = 0;

// Biet thoi diem bat dau an toan de reset
unsigned long safeSince = 0;

// RFID debounce
unsigned long lastCardTime1 = 0;
unsigned long lastCardTime2 = 0;

// ============================================================
// BLYNK - TRANG THAI DIEU KHIEN
// V11: 0=AUTO, 1=MANUAL
// ============================================================
bool manualMode = false;
bool manualPump = false;
bool manualFan = false;
bool manualRedLED = false;
bool manualYellowLED = false;
AlarmState lastBlynkAlarmState = (AlarmState)-1;
unsigned long lastBlynkConnectAttempt = 0;

String alarmStateText(AlarmState state) {
  switch (state) {
    case SMOKE: return "KHOI / GAS";
    case FIRE: return "PHAT HIEN CHAY";
    case FIRE_SMOKE: return "CHAY + KHOI";
    default: return "AN TOAN";
  }
}

void updateActuators(AlarmState state);
void setDoorState(bool openDoor);

// Chi ap dung lenh thu cong khi KHONG co bao dong.
// Bao dong lua/khoi luon duoc uu tien cao hon Blynk.
void applyManualOutputs() {
  if (currentState != SAFE) {
    updateActuators(currentState);
    return;
  }

  if (manualMode) {
    digitalWrite(PUMP_PIN, manualPump ? RELAY_ON : RELAY_OFF);
    digitalWrite(FAN_PIN, manualFan ? RELAY_ON : RELAY_OFF);
    digitalWrite(LED_RED_PIN, manualRedLED ? HIGH : LOW);
    digitalWrite(LED_YELLOW_PIN, manualYellowLED ? HIGH : LOW);
  } else {
    // AUTO va SAFE: tat thiet bi chap hanh; LED/canh bao do handleAlarm quan ly.
    digitalWrite(PUMP_PIN, RELAY_OFF);
    digitalWrite(FAN_PIN, RELAY_OFF);
    digitalWrite(LED_RED_PIN, LOW);
    digitalWrite(LED_YELLOW_PIN, LOW);
  }
}

// CACHE DU LIEU BLYNK - GIAM SO LAN GUI, KHONG ANH HUONG BAO CHAY
// V0: so nguoi - gui khi thay doi
// V1: trang thai bao chay - gui dinh ky 2 giay
// V2: MQ-2 ADC - gui dinh ky 2 giay
// V3-V6, V12: gui khi trang thai thay doi
int lastSentPeople = -1;
int lastSentPump = -1;
int lastSentFan = -1;
int lastSentRedLED = -1;
int lastSentYellowLED = -1;
int lastSentDoor = -1;

unsigned long lastBlynkSensorSend = 0;
const unsigned long BLYNK_SENSOR_INTERVAL = 2000UL;

void resetBlynkDataCache() {
  lastSentPeople = -1;
  lastSentPump = -1;
  lastSentFan = -1;
  lastSentRedLED = -1;
  lastSentYellowLED = -1;
  lastSentDoor = -1;
  lastBlynkSensorSend = 0;
}

void sendBlynkData() {
  // Chi gui du lieu khi Blynk dang online. Khong de ket noi Cloud
  // lam cham viec doc cam bien va dieu khien tai cho.
  if (!Blynk.connected()) return;

  // V1 + V2: cap nhat dinh ky 2 giay.
  if (lastBlynkSensorSend == 0 ||
      millis() - lastBlynkSensorSend >= BLYNK_SENSOR_INTERVAL) {
    Blynk.virtualWrite(V1, alarmStateText(currentState));
    Blynk.virtualWrite(V2, analogRead(GAS_ANALOG_PIN));
    lastBlynkSensorSend = millis();
  }

  // V0: chi gui khi so nguoi thay doi.
  if (peopleInsideCount != lastSentPeople) {
    Blynk.virtualWrite(V0, peopleInsideCount);
    lastSentPeople = peopleInsideCount;
  }

  // V3: bom.
  int pumpState = (digitalRead(PUMP_PIN) == RELAY_ON) ? 1 : 0;
  if (pumpState != lastSentPump) {
    Blynk.virtualWrite(V3, pumpState);
    lastSentPump = pumpState;
  }

  // V4: quat.
  int fanState = (digitalRead(FAN_PIN) == RELAY_ON) ? 1 : 0;
  if (fanState != lastSentFan) {
    Blynk.virtualWrite(V4, fanState);
    lastSentFan = fanState;
  }

  // V5: LED do.
  int redState = (digitalRead(LED_RED_PIN) == HIGH) ? 1 : 0;
  if (redState != lastSentRedLED) {
    Blynk.virtualWrite(V5, redState);
    lastSentRedLED = redState;
  }

  // V6: LED vang.
  int yellowState = (digitalRead(LED_YELLOW_PIN) == HIGH) ? 1 : 0;
  if (yellowState != lastSentYellowLED) {
    Blynk.virtualWrite(V6, yellowState);
    lastSentYellowLED = yellowState;
  }

  // V12: cua servo.
  int doorState = doorOpen ? 1 : 0;
  if (doorState != lastSentDoor) {
    Blynk.virtualWrite(V12, doorState);
    lastSentDoor = doorState;
  }
}

void checkBlynkAlarmEvents() {
  if (!Blynk.connected()) return;
  if (currentState == lastBlynkAlarmState) return;

  if (currentState == SMOKE) {
    Blynk.logEvent("gas_warning", "CANH BAO: PHAT HIEN KHOI/GAS!");
  } else if (currentState == FIRE) {
    Blynk.logEvent("fire_alarm", "CANH BAO: PHAT HIEN LUA!");
  } else if (currentState == FIRE_SMOKE) {
    Blynk.logEvent("fire_smoke", "CANH BAO: PHAT HIEN LUA VA KHOI!");
  }
  lastBlynkAlarmState = currentState;
}

BLYNK_CONNECTED() {
  // Reset cache de gui lai mot lan trang thai hien tai sau khi ket noi lai.
  resetBlynkDataCache();

  // Lay lai gia tri cac nut dieu khien da luu tren Blynk.
  Blynk.syncVirtual(V7);
  Blynk.syncVirtual(V8);
  Blynk.syncVirtual(V9);
  Blynk.syncVirtual(V10);
  Blynk.syncVirtual(V11);

  // Gui mot lan cac trang thai hien tai sau khi Cloud ket noi.
  sendBlynkData();
}

// ---- Ham dieu khien DUNG CHUNG cho Blynk va Web (Firebase) ----
void setManualModeCmd(bool v) { manualMode = v; applyManualOutputs(); }
void setManualPumpCmd(bool v) { manualPump = v; applyManualOutputs(); }
void setManualFanCmd(bool v)  { manualFan = v;  applyManualOutputs(); }

// Lenh cua: khi co lua/khoi thi luon giu cua MO (uu tien an toan).
// Khi da an toan, lenh nay la cach duy nhat de mo/dong cua va giai khoa sau su co.
void doorCommand(bool requestedOpen) {
  if (currentState != SAFE) {
    rfidDoorTimerActive = false;
    setDoorState(true);
    if (Blynk.connected()) {
      Blynk.virtualWrite(V12, 1);
      lastSentDoor = 1;
    }
    return;
  }
  rfidDoorTimerActive = false;
  alarmDoorLock = false;
  setDoorState(requestedOpen);
}

BLYNK_WRITE(V7)  { setManualPumpCmd(param.asInt() == 1); }
BLYNK_WRITE(V8)  { setManualFanCmd(param.asInt() == 1); }
BLYNK_WRITE(V9)  { manualRedLED = param.asInt() == 1; applyManualOutputs(); }
BLYNK_WRITE(V10) { manualYellowLED = param.asInt() == 1; applyManualOutputs(); }
BLYNK_WRITE(V11) { setManualModeCmd(param.asInt() == 1); }
BLYNK_WRITE(V12) { doorCommand(param.asInt() == 1); }

// ============================================================
// 6B. DIEU KHIEN CUA SERVO
// ============================================================

void setDoorState(bool openDoor) {
  if (doorOpen == openDoor) return;  // Tranh ghi servo lap lai lien tuc

  doorOpen = openDoor;
  doorServo.write(doorOpen ? DOOR_OPEN_ANGLE : DOOR_CLOSE_ANGLE);

  Serial.print("CUA SERVO: ");
  Serial.println(doorOpen ? "DANG MO" : "DANG DONG");

  if (Blynk.connected()) {
    Blynk.virtualWrite(V12, doorOpen ? 1 : 0);
    lastSentDoor = doorOpen ? 1 : 0;
  }
}

void openDoorForAlarm() {
  // Canh bao co muc uu tien cao nhat; huy timer RFID va khoa cua
  // cho den khi nguoi dung dieu khien tu Blynk sau khi an toan.
  rfidDoorTimerActive = false;
  alarmDoorLock = true;
  setDoorState(true);
}

// Mo cua 5 giay khi quet the hop le, chi trong trang thai an toan.
void openDoorForRFID() {
  // Da tung co su co: khong cho RFID mo/dong cua, ke ca khi
  // cam bien da an toan. Chi Blynk moi duoc giai khoa.
  if (alarmDoorLock) {
    rfidDoorTimerActive = false;
    return;
  }

  if (currentState != SAFE) {
    // Khi co nguy hiem, cua da duoc giu mo boi handleAlarm().
    rfidDoorTimerActive = false;
    setDoorState(true);
    return;
  }

  setDoorState(true);
  rfidDoorOpenAt = millis();
  rfidDoorTimerActive = true;
  Serial.println("RFID HOP LE: MO CUA 5 GIAY.");
}

// Timer dong cua RFID khong dung delay(), khong lam tre cac tac vu khac.
void handleRFIDDoorTimer() {
  if (alarmDoorLock) {
    rfidDoorTimerActive = false;
    setDoorState(true);
    return;
  }
  if (!rfidDoorTimerActive) return;

  // Bao chay / thoi gian duy tri bao dong huy timer va giu cua mo.
  if (currentState != SAFE) {
    rfidDoorTimerActive = false;
    setDoorState(true);
    return;
  }

  if (millis() - rfidDoorOpenAt >= RFID_DOOR_OPEN_MS) {
    rfidDoorTimerActive = false;
    setDoorState(false);
    Serial.println("HET 5 GIAY RFID: DONG CUA.");
  }
}

// ============================================================
// 7. CAC HAM LCD
// ============================================================

void showPeople() {
  lcd.setCursor(0, 1);
  lcd.print("                ");
  lcd.setCursor(0, 1);
  lcd.print("So nguoi: ");
  lcd.print(peopleInsideCount);
}

void showAlarmLCD(AlarmState state) {
  lcd.setCursor(0, 0);
  lcd.print("                ");

  lcd.setCursor(0, 0);

  switch (state) {
    case SAFE:
      lcd.print("AN TOAN");
      break;

    case SMOKE:
      lcd.print("CO KHOI! QUAT");
      break;

    case FIRE:
      lcd.print("CO LUA! BOM");
      break;

    case FIRE_SMOKE:
      lcd.print("LUA + KHOI");
      break;
  }

  showPeople();
}

void showNormalLCD() {
  lcd.setCursor(0, 0);
  lcd.print("                ");
  lcd.setCursor(0, 0);
  lcd.print("HT BINH THUONG");

  showPeople();
}

// ============================================================
// 8. TIM UID
// ============================================================

int findInsideUID(String uid) {
  for (int i = 0; i < peopleInsideCount; i++) {
    if (insideUIDs[i] == uid) {
      return i;
    }
  }
  return -1;
}

// ============================================================
// 9. BAO DONG KHONG BLOCK
// ============================================================

void updateAlarmOutputs(AlarmState state) {
  // SAFE
  if (state == SAFE) {
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_YELLOW_PIN, LOW);
    digitalWrite(LED_RED_PIN, LOW);

    alarmOutputState = false;
    return;
  }

  // Toc do nhap nhay:
  // Khoi: cham
  // Lua: nhanh
  unsigned long interval;

  if (state == SMOKE) {
    interval = 500;
  } else {
    interval = 150;
  }

  if (millis() - lastAlarmToggle >= interval) {
    lastAlarmToggle = millis();
    alarmOutputState = !alarmOutputState;

    digitalWrite(BUZZER_PIN, alarmOutputState);

    if (state == SMOKE) {
      // Chi co khoi -> LED vang nhap nhay
      digitalWrite(LED_YELLOW_PIN, alarmOutputState);
      digitalWrite(LED_RED_PIN, LOW);
    }
    else if (state == FIRE) {
      // Chi co lua -> LED do nhap nhay
      digitalWrite(LED_RED_PIN, alarmOutputState);
      digitalWrite(LED_YELLOW_PIN, LOW);
    }
    else if (state == FIRE_SMOKE) {
      // Co ca lua + khoi -> ca LED do va vang nhap nhay
      digitalWrite(LED_RED_PIN, alarmOutputState);
      digitalWrite(LED_YELLOW_PIN, alarmOutputState);
    }
  }
}

// ============================================================
// 10. DIEU KHIEN BOM + QUAT
// ============================================================

void updateActuators(AlarmState state) {
  if (state == FIRE || state == FIRE_SMOKE) {
    // Co lua -> bom ON
    digitalWrite(PUMP_PIN, RELAY_ON);
  } else {
    digitalWrite(PUMP_PIN, RELAY_OFF);
  }

  if (state == SMOKE) {
    // Chi co khoi -> quat ON
    digitalWrite(FAN_PIN, RELAY_ON);
  } else {
    // Co lua (ke ca lua + khoi) -> khong chay quat
    digitalWrite(FAN_PIN, RELAY_OFF);
  }
}

// ============================================================
// 11. DOC TRANG THAI CAM BIEN
// ============================================================

AlarmState readAlarmState() {
  bool flame = (digitalRead(FLAME_PIN) == FLAME_ACTIVE);
  bool smoke = (digitalRead(SMOKE_PIN) == SMOKE_ACTIVE);

  if (flame && smoke) {
    return FIRE_SMOKE;
  }

  if (flame) {
    return FIRE;
  }

  if (smoke) {
    return SMOKE;
  }

  return SAFE;
}

// ============================================================
// 12. XU LY TRANG THAI BAO CHAY
// ============================================================

void handleAlarm() {
  AlarmState sensorState = readAlarmState();

  // ==========================================================
  // 1. Co lua/khoi: xu ly ngay lap tuc
  // ==========================================================
  if (sensorState != SAFE) {
    // Uu tien mo cua ngay khi phat hien lua/khoi.
    openDoorForAlarm();

    // Neu dang trong thoi gian cho tat ma lua/khoi xuat hien lai
    // thi huy bo dem 4,5 giay.
    safeSince = 0;

    // Chi cap nhat khi trang thai thuc su thay doi.
    if (sensorState != currentState) {
      currentState = sensorState;

      Serial.println("--------------------------------");
      switch (currentState) {
        case SMOKE:
          Serial.println("CANH BAO: CO KHOI");
          break;
        case FIRE:
          Serial.println("CANH BAO: CO LUA");
          break;
        case FIRE_SMOKE:
          Serial.println("CANH BAO: CO LUA + KHOI");
          break;
        default:
          break;
      }

      updateActuators(currentState);
      showAlarmLCD(currentState);
      lastState = currentState;

      // Reset toc do nhap nhay de bat dau lai tu dau.
      lastAlarmToggle = millis();
      alarmOutputState = false;
    }

    // Dieu khien bom/quat va LED/coi ngay khi co su co.
    updateActuators(currentState);
    updateAlarmOutputs(currentState);
    return;
  }

  // ==========================================================
  // 2. Cam bien da het lua/khoi:
  //    GIU NGUYEN CANH BAO THEM 4,5 GIAY ROI MOI TAT
  // ==========================================================
  if (currentState != SAFE) {
    if (safeSince == 0) {
      safeSince = millis();
      Serial.println("CANH BAO: LUA/KHOI DA HET - GIU TIN HIEU 4.5 GIAY");
    }

    // Trong 4,5 giay nay van giu bom/quat/coi/LED theo
    // trang thai canh bao truoc do.
    updateActuators(currentState);
    updateAlarmOutputs(currentState);

    if (millis() - safeSince >= ALARM_CLEAR_DELAY_MS) {
      currentState = SAFE;
      lastState = SAFE;
      safeSince = 0;

      // Tat toan bo sau khi het 4,5 giay.
      digitalWrite(BUZZER_PIN, LOW);
      digitalWrite(LED_YELLOW_PIN, LOW);
      digitalWrite(LED_RED_PIN, LOW);
      digitalWrite(PUMP_PIN, RELAY_OFF);
      digitalWrite(FAN_PIN, RELAY_OFF);

      alarmOutputState = false;
      Serial.println("TRANG THAI: AN TOAN - DA TAT CANH BAO");
      showAlarmLCD(SAFE);
    }
    return;
  }

  // ==========================================================
  // 3. Binh thuong
  // ==========================================================
  digitalWrite(BUZZER_PIN, LOW);
  if (manualMode) {
    applyManualOutputs();
  } else {
    digitalWrite(LED_YELLOW_PIN, LOW);
    digitalWrite(LED_RED_PIN, LOW);
    digitalWrite(PUMP_PIN, RELAY_OFF);
    digitalWrite(FAN_PIN, RELAY_OFF);
  }
}

// ============================================================
// 13. BEEP XAC NHAN RFID
// ============================================================

void beepRFID() {
  // Khong dung beep khi dang bao dong de tranh lam sai nhiem vu
  if (currentState != SAFE) {
    return;
  }

  digitalWrite(BUZZER_PIN, HIGH);
  delay(80);
  digitalWrite(BUZZER_PIN, LOW);
}

// ============================================================
// 14. DOC RFID
// ============================================================

void readUID(MFRC522 &reader, const char* readerName, unsigned long &lastCardTime) {
  // Khong tra cuu UID khi danh sach Google Sheets chua tai xong.
  // Loop se thu nap danh sach ngay khi Wi-Fi da ket noi.
  if (!sheetLoaded || studentCount <= 0) {
    return;
  }

  if (!reader.PICC_IsNewCardPresent()) {
    return;
  }

  if (!reader.PICC_ReadCardSerial()) {
    return;
  }

  // Chong quet lap trong 1.5 giay
  if (millis() - lastCardTime < RFID_DEBOUNCE_MS) {
    reader.PICC_HaltA();
    reader.PCD_StopCrypto1();
    return;
  }

  lastCardTime = millis();

  String uidString = "";

  for (byte i = 0; i < reader.uid.size; i++) {
    if (reader.uid.uidByte[i] < 0x10) {
      uidString += "0";
    }

    uidString += String(reader.uid.uidByte[i], HEX);
  }

  uidString.toUpperCase();

  Serial.println("================================");
  Serial.print("DA DOC THE: ");
  Serial.println(readerName);
  Serial.println("UID: " + uidString);

  // Tim ten hoc sinh
  char uidBuffer[21];
  uidString.toCharArray(uidBuffer, sizeof(uidBuffer));

  char* studentName = getStudentNameById(uidBuffer);

  if (studentName == nullptr) {
    Serial.println("THE CHUA CO TRONG GOOGLE SHEETS");

    // Van ket thuc giao dich RFID
    reader.PICC_HaltA();
    reader.PCD_StopCrypto1();
    return;
  }

  // ========================================================
  // runMode = 2: tu dong doi VAO <-> RA
  // ========================================================

  if (runMode == 2) {

    // Luu trang thai can ghi Sheets, KHONG cho HTTP xong moi cap nhat LCD/coi.
    String logDirection = "";
    int foundIndex = findInsideUID(uidString);

    // ----------------------------------------------
    // RA
    // ----------------------------------------------
    if (foundIndex >= 0) {

      for (int i = foundIndex; i < peopleInsideCount - 1; i++) {
        insideUIDs[i] = insideUIDs[i + 1];
      }

      insideUIDs[peopleInsideCount - 1] = "";
      peopleInsideCount--;

      InOutState = 1;

      Serial.println("Trang thai: RA (-1)");
      Serial.print("Ho ten: ");
      Serial.println(studentName);
      Serial.print("So nguoi hien tai: ");
      Serial.println(peopleInsideCount);

      logDirection = "RA";
    }

    // ----------------------------------------------
    // VAO
    // ----------------------------------------------
    else {

      if (peopleInsideCount >= MAX_STUDENTS) {
        Serial.println("DANH SACH NGUOI BEN TRONG DA DAY");

        reader.PICC_HaltA();
        reader.PCD_StopCrypto1();
        return;
      }

      insideUIDs[peopleInsideCount] = uidString;
      peopleInsideCount++;

      InOutState = 0;

      Serial.println("Trang thai: VAO (+1)");
      Serial.print("Ho ten: ");
      Serial.println(studentName);
      Serial.print("So nguoi hien tai: ");
      Serial.println(peopleInsideCount);

      logDirection = "VAO";
    }

    // The hop le va giao dich VAO/RA thanh cong: mo cua 5 giay.
    // Ham nay khong anh huong den dem nguoi hay ghi Google Sheets.
    openDoorForRFID();

    // CAP NHAT TAI CHO TRUOC: LCD/coi khong phai doi phan hoi Google Sheets.
    showPeople();
    beepRFID();

    // So nguoi se duoc sendBlynkData() gui khi gia tri thay doi.
    // Khong gui V0 truc tiep tai day de tranh message trung lap.

    // Ghi Sheets sau khi da cap nhat LCD/coi/Blynk.
    // HTTPClient van co the block loop trong luc cho may chu phan hoi,
    // nhung khong con lam tre phan hoi tai cho sau khi quet the.
    if (logDirection.length() > 0) {
      queueRfidLog(String(studentName), logDirection, peopleInsideCount);
      writeLogSheet(uidString, studentName, logDirection);
    }
  }

  reader.PICC_HaltA();
  reader.PCD_StopCrypto1();
}

// ============================================================
// 15. WIFI
// ============================================================

void handleWiFi() {
  // Wi-Fi được quản lý bởi wifiConfig.h; không gọi WiFi.begin liên tục.
  // Giữ hàm này để tương thích với cấu trúc loop hiện có.
}

// ============================================================
// 16. DOC DANH SACH TU GOOGLE SHEETS
// ============================================================

// Chuan hoa UID: bo khoang trang, dau hai cham/gach ngang va tien to 0x.
String normalizeUID(String value) {
  value.trim();
  value.toUpperCase();
  value.replace(" ", "");
  value.replace("\t", "");
  value.replace("\r", "");
  value.replace("\n", "");
  value.replace(":", "");
  value.replace("-", "");
  if (value.startsWith("0X")) value.remove(0, 2);
  return value;
}

bool readDataSheet() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Chua co Wi-Fi, bo qua doc Google Sheets.");
    return false;
  }


  String Read_Data_URL = Web_App_URL + "?sts=read";
  Serial.println();
  Serial.println("========================================");
  Serial.println("DANG DOC DANH SACH TU GOOGLE SHEETS...");

  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  if (!http.begin(Read_Data_URL)) {
    Serial.println("LOI: khong khoi tao duoc HTTP.");
    return false;
  }

  int httpCode = http.GET();
  Serial.print("HTTP Status Code: ");
  Serial.println(httpCode);

  bool success = false;
  if (httpCode == HTTP_CODE_OK) {
    String payload = http.getString();
    payload.trim();
    Serial.println("Du lieu Google Sheets tra ve:");
    Serial.println(payload);

    // Apps Script hien tai tra ve getDisplayValues() A2:C11 duoi dang
    // chuoi phan tach bang dau phay: ID,CODE,NAME,ID,CODE,NAME,...
    // Khong dung indexOf() theo tung nhom de tranh bi lech khi o trong.
    Student tempStudents[MAX_STUDENTS];
    int tempCount = 0;
    int fieldIndex = 0;
    int fieldStart = 0;
    String fields[3];

    for (int i = 0; i <= payload.length(); i++) {
      if (i == payload.length() || payload.charAt(i) == ',') {
        String field = payload.substring(fieldStart, i);
        field.trim();
        fields[fieldIndex] = field;
        fieldIndex++;
        fieldStart = i + 1;

        if (fieldIndex == 3) {
          String idValue = fields[0];
          String codeValue = normalizeUID(fields[1]);
          String nameValue = fields[2];

          // Chi nap dong co ca UID va ten. Dong trong trong A2:C11 bi bo qua.
          if (codeValue.length() > 0 && nameValue.length() > 0 && tempCount < MAX_STUDENTS) {
            tempStudents[tempCount].id = idValue;
            codeValue.toCharArray(tempStudents[tempCount].code,
                                  sizeof(tempStudents[tempCount].code));
            nameValue.toCharArray(tempStudents[tempCount].name,
                                  sizeof(tempStudents[tempCount].name));

            Serial.print("Dong "); Serial.print(tempCount + 1);
            Serial.print(" | ID="); Serial.print(tempStudents[tempCount].id);
            Serial.print(" | UID="); Serial.print(tempStudents[tempCount].code);
            Serial.print(" | Ten="); Serial.println(tempStudents[tempCount].name);
            tempCount++;
          }
          fieldIndex = 0;
        }
      }
    }

    // Chi thay danh sach cu khi phan hoi doc duoc it nhat mot dong hop le.
    if (tempCount > 0) {
      studentCount = tempCount;
      for (int i = 0; i < tempCount; i++) {
        students[i] = tempStudents[i];
      }
      success = true;
      Serial.print("THANH CONG: da nap ");
      Serial.print(studentCount);
      Serial.println(" the RFID tu Google Sheets.");
    } else {
      Serial.println("LOI: HTTP thanh cong nhung khong tim thay dong du lieu hop le.");
      Serial.println("Kiem tra DANHSACH!A2:C11 va cot B phai la UID that cua the.");
      Serial.println("Neu Payload la trang HTML/bao loi, hay kiem tra URL va quyen deploy Apps Script.");
    }
  } else {
    Serial.println("LOI HTTP khi doc Google Sheets. Kiem tra Wi-Fi, URL /exec va Apps Script deploy.");
    if (httpCode > 0) {
      Serial.println(http.getString());
    }
  }

  http.end();
  Serial.println("========================================");
  return success;
}

// Tim ten theo UID da chuan hoa de khong bi loi do chu thuong/dau cach/dau hai cham.
char* getStudentNameById(char* uid) {
  String scannedUID = normalizeUID(String(uid));
  for (int i = 0; i < studentCount; i++) {
    if (normalizeUID(String(students[i].code)) == scannedUID) {
      return students[i].name;
    }
  }
  return nullptr;
}

// ============================================================
// 18. GHI LOG VAO/RA GOOGLE SHEETS
// ============================================================

void writeLogSheet(String uidString, char* studentName, String inout) {

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Khong co WiFi -> khong the ghi Google Sheets");
    return;
  }

  String Send_Data_URL = Web_App_URL;
  Send_Data_URL += "?sts=writelog";
  Send_Data_URL += "&uid=" + urlencode(uidString);
  Send_Data_URL += "&name=" + urlencode(String(studentName));
  Send_Data_URL += "&inout=" + urlencode(inout);

  Serial.println();
  Serial.println("-------------");
  Serial.println("GHI LOG GOOGLE SHEETS");
  Serial.println(Send_Data_URL);

  HTTPClient http;

  http.begin(Send_Data_URL.c_str());
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  int httpCode = http.GET();

  Serial.print("HTTP Status Code: ");
  Serial.println(httpCode);

  if (httpCode > 0) {
    String payload = http.getString();

    Serial.println("Payload:");
    Serial.println(payload);
  }

  http.end();

  Serial.println("-------------");
}

// ============================================================
// 19. GHI UID VAO GOOGLE SHEETS
// ============================================================

void writeUIDSheet(String uidString) {

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  String Send_Data_URL = Web_App_URL + "?sts=writeuid";
  Send_Data_URL += "&uid=" + urlencode(uidString);

  HTTPClient http;

  http.begin(Send_Data_URL.c_str());
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  int httpCode = http.GET();

  Serial.print("Write UID HTTP Code: ");
  Serial.println(httpCode);

  if (httpCode > 0) {
    Serial.println(http.getString());
  }

  http.end();
}

// ============================================================
// 20. URL ENCODE
// ============================================================

String urlencode(String str) {

  String encodedString = "";

  char c;
  char code0;
  char code1;

  for (int i = 0; i < str.length(); i++) {

    c = str.charAt(i);

    if (c == ' ') {
      encodedString += '+';
    }

    else if (isalnum((unsigned char)c)) {
      encodedString += c;
    }

    else {

      code1 = (c & 0x0F) + '0';

      if ((c & 0x0F) > 9) {
        code1 = (c & 0x0F) - 10 + 'A';
      }

      c = (c >> 4) & 0x0F;

      code0 = c + '0';

      if (c > 9) {
        code0 = c - 10 + 'A';
      }

      encodedString += '%';
      encodedString += code0;
      encodedString += code1;
    }

    yield();
  }

  return encodedString;
}

// ============================================================
// FIREBASE - CALLBACK VA KHOI TAO BAT DONG BO
// ============================================================

const char* alarmCode(AlarmState st) {
  switch (st) {
    case SMOKE: return "SMOKE";
    case FIRE: return "FIRE";
    case FIRE_SMOKE: return "FIRE_SMOKE";
    default: return "SAFE";
  }
}

const char* jb(bool v) { return v ? "true" : "false"; }

// Xu ly lenh tu web. Web gui TOAN BO trang thai mong muon kem "seq" (moi lenh mot so moi).
// ESP32 chi ap dung khi seq thay doi, nen lenh khong bi lap lai/ghi de Blynk lien tuc.
void handleControlPayload(const String &payload) {
  if (payload.length() == 0 || payload == "null") return;

  DynamicJsonDocument doc(384);
  if (deserializeJson(doc, payload)) {
    Serial.println("[Firebase] Lenh control khong hop le (JSON loi).");
    return;
  }

  double seq = doc["seq"] | 0.0;
  if (seq == fbLastControlSeq) return;
  fbLastControlSeq = seq;

  const char* modeStr = doc["mode"] | "AUTO";
  bool wantManual = (strcmp(modeStr, "MANUAL") == 0);
  bool wantPump = doc["pump"] | false;
  bool wantFan = doc["fan"] | false;

  Serial.printf("[Web] Lenh moi: mode=%s pump=%d fan=%d\n", modeStr, wantPump, wantFan);

  setManualModeCmd(wantManual);
  setManualPumpCmd(wantManual && wantPump);
  setManualFanCmd(wantManual && wantFan);

  // Chi doi cua khi lenh khac trang thai thuc te (tranh vo tinh giai khoa cua sau su co).
  if (!doc["door"].isNull()) {
    bool wantDoor = doc["door"] | false;
    if (wantDoor != doorOpen) doorCommand(wantDoor);
  }
  // Co bao dong: applyManualOutputs/doorCommand van giu quyen uu tien cua bao chay.
}

void firebaseAuthCallback(AsyncResult &aResult) {
  String uid = aResult.uid();

  if (aResult.isError()) {
    Serial.printf("[Firebase] Loi (%s): %s\n", uid.c_str(),
                  aResult.error().message().c_str());
    if (uid == "sensorsWrite") fbSensorJob.busy = false;
    else if (uid == "ctrlGet") fbControlJob.busy = false;
    else if (uid == "alertPush") fbAlertJob.busy = false;
    else if (uid == "rfidPush") fbRfidJob.busy = false;
    return;
  }

  if (aResult.isEvent()) {
    Serial.printf("[Firebase] Su kien: %s\n",
                  aResult.eventLog().message().c_str());
  }

  if (aResult.available()) {
    // Log de kiem tra ket noi (bo qua sensorsWrite/ctrlGet vi lap lai lien tuc).
    if (uid == "ctrlSeed" || uid == "alertPush" || uid == "rfidPush") {
      Serial.printf("[Firebase] OK (%s): %s\n", uid.c_str(), aResult.c_str());
    }
    if (uid == "sensorsWrite") fbSensorJob.busy = false;
    else if (uid == "alertPush") fbAlertJob.busy = false;
    else if (uid == "rfidPush") fbRfidJob.busy = false;
    else if (uid == "ctrlGet") {
      fbControlJob.busy = false;
      handleControlPayload(String(aResult.c_str()));
    }
  }
}

void firebaseSyncLoop() {
  if (!firebaseInitialized || !firebaseApp.ready()) return;
  unsigned long now = millis();

  // Chong ket yeu cau: het thoi gian thi cho phep gui lai.
  if (fbSensorJob.busy  && now - fbSensorJob.since  > FB_REQUEST_TIMEOUT_MS) fbSensorJob.busy = false;
  if (fbControlJob.busy && now - fbControlJob.since > FB_REQUEST_TIMEOUT_MS) fbControlJob.busy = false;
  if (fbAlertJob.busy   && now - fbAlertJob.since   > FB_REQUEST_TIMEOUT_MS) fbAlertJob.busy = false;
  if (fbRfidJob.busy    && now - fbRfidJob.since    > FB_REQUEST_TIMEOUT_MS) fbRfidJob.busy = false;

  bool pumpOn = (digitalRead(PUMP_PIN) == RELAY_ON);
  bool fanOn  = (digitalRead(FAN_PIN) == RELAY_ON);

  // 0. Lan dau: dong bo nhanh control/ theo trang thai that cua thiet bi.
  if (!fbControlSeeded) {
    Serial.println("[Firebase] Dong bo control/ lan dau...");
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"mode\":\"%s\",\"pump\":%s,\"fan\":%s,\"door\":%s,\"seq\":0}",
             manualMode ? "MANUAL" : "AUTO", jb(pumpOn), jb(fanOn), jb(doorOpen));
    String json(buf);
    firebaseDB.set<object_t>(firebaseClient, "/control", object_t(json),
                             firebaseAuthCallback, "ctrlSeed");
    fbControlSeeded = true;
    fbLastControlSeq = 0;
    fbControlAskedAt = now;
    return;
  }

  // 1. Gui du lieu cam bien/trang thai len sensors/
  bool smoke = (digitalRead(SMOKE_PIN) == SMOKE_ACTIVE);
  bool flame = (digitalRead(FLAME_PIN) == FLAME_ACTIVE);

  char sig[64];
  snprintf(sig, sizeof(sig), "%d|%d%d%d%d%d|%d|%d", (int)currentState, pumpOn, fanOn,
           doorOpen, smoke, flame, peopleInsideCount, manualMode);
  bool changed = strcmp(sig, fbLastSig) != 0;
  bool due = (fbSensorSentAt == 0) || (now - fbSensorSentAt >= FB_SENSOR_INTERVAL_MS);

  if (!fbSensorJob.busy &&
      (due || (changed && now - fbSensorSentAt >= FB_MIN_SEND_GAP_MS))) {
    char buf[320];
    snprintf(buf, sizeof(buf),
             "{\"gasAnalog\":%d,\"smoke\":%s,\"flame\":%s,\"alarmState\":\"%s\","
             "\"pump\":%s,\"fan\":%s,\"door\":%s,\"mode\":\"%s\","
             "\"peopleInside\":%d,\"updatedAt\":{\".sv\":\"timestamp\"}}",
             analogRead(GAS_ANALOG_PIN), jb(smoke), jb(flame), alarmCode(currentState),
             jb(pumpOn), jb(fanOn), jb(doorOpen), manualMode ? "MANUAL" : "AUTO",
             peopleInsideCount);
    String json(buf);
    firebaseDB.set<object_t>(firebaseClient, "/sensors", object_t(json),
                             firebaseAuthCallback, "sensorsWrite");
    fbSensorJob.busy = true;
    fbSensorJob.since = now;
    fbSensorSentAt = now;
    strcpy(fbLastSig, sig);
  }

  // 2. Doc lenh dieu khien tu web
  if (!fbControlJob.busy && now - fbControlAskedAt >= FB_CONTROL_POLL_MS) {
    firebaseDB.get(firebaseClient, "/control", firebaseAuthCallback, false, "ctrlGet");
    fbControlJob.busy = true;
    fbControlJob.since = now;
    fbControlAskedAt = now;
  }

  // 3. Ghi lich su canh bao khi trang thai bao chay doi
  if ((int)currentState != fbLastAlarmLogged) {
    fbPendingAlert = (int)currentState;
    fbLastAlarmLogged = (int)currentState;
  }
  if (fbPendingAlert >= 0 && !fbAlertJob.busy) {
    char buf[200];
    snprintf(buf, sizeof(buf),
             "{\"type\":\"%s\",\"gasAnalog\":%d,\"time\":{\".sv\":\"timestamp\"}}",
             alarmCode((AlarmState)fbPendingAlert), analogRead(GAS_ANALOG_PIN));
    String json(buf);
    firebaseDB.push<object_t>(firebaseClient, "/alerts", object_t(json),
                              firebaseAuthCallback, "alertPush");
    fbAlertJob.busy = true;
    fbAlertJob.since = now;
    fbPendingAlert = -1;
  }

  // 4. Ghi lich su RFID VAO/RA
  if (fbPendingRfidJson.length() > 0 && !fbRfidJob.busy) {
    Serial.println("[Firebase] Dang gui lich su RFID len web...");
    firebaseDB.push<object_t>(firebaseClient, "/rfidLogs", object_t(fbPendingRfidJson),
                              firebaseAuthCallback, "rfidPush");
    fbRfidJob.busy = true;
    fbRfidJob.since = now;
    fbPendingRfidJson = "";
  }
}

void firebaseBegin() {
  if (firebaseInitialized) return;
  if (WiFi.status() != WL_CONNECTED) return;

  // Thu khoi tao lai theo chu ky neu Wi-Fi chua san sang.
  if (lastFirebaseInitAttempt != 0 &&
      millis() - lastFirebaseInitAttempt < FIREBASE_INIT_RETRY_MS) {
    return;
  }
  lastFirebaseInitAttempt = millis();

  Serial.println("[Firebase] Dang khoi tao...");

  // WiFiClientSecure la SSL client tren ESP32-S3.
  // setInsecure chi dung tam thoi trong giai doan thu nghiem.
  firebaseSSL.setInsecure();

  initializeApp(
    firebaseClient,
    firebaseApp,
    getAuth(firebaseAuth),
    firebaseAuthCallback,
    "FirebaseAuth"
  );

  firebaseApp.getApp<RealtimeDatabase>(firebaseDB);
  firebaseDB.url(FIREBASE_DATABASE_URL);

  firebaseInitialized = true;
  Serial.println("[Firebase] Da gui yeu cau khoi tao/xac thuc.");
}

// ============================================================
// 21. SETUP
// ============================================================

void setup() {

  Serial.begin(115200);

  delay(300);

  Serial.println();
  Serial.println("========================================");
  Serial.println("  BAO CHAY + RFID + SERVO + GOOGLE SHEETS + BLYNK");
  Serial.println("  ESP32-S3");
  Serial.println("========================================");

  // ----------------------------------------------------------
  // GPIO
  // ----------------------------------------------------------

  pinMode(FLAME_PIN, INPUT);
  pinMode(SMOKE_PIN, INPUT);
  pinMode(GAS_ANALOG_PIN, INPUT);
  analogReadResolution(12);  // ADC 12-bit: 0-4095
  // Dat dai do ADC cho ESP32-S3; gia tri doc duoc thuong trong khoang 0-4095.
  analogSetPinAttenuation(GAS_ANALOG_PIN, ADC_11db);

  pinMode(BUZZER_PIN, OUTPUT);

  pinMode(PUMP_PIN, OUTPUT);
  pinMode(FAN_PIN, OUTPUT);

  pinMode(LED_YELLOW_PIN, OUTPUT);
  pinMode(LED_RED_PIN, OUTPUT);

  // Servo cua: GPIO2, nguon 5V rieng, GND noi chung voi ESP32-S3.
  doorServo.setPeriodHertz(50);
  doorServo.attach(SERVO_PIN, SERVO_MIN_US, SERVO_MAX_US);
  doorServo.write(DOOR_CLOSE_ANGLE);
  doorOpen = false;
  rfidDoorTimerActive = false;
  alarmDoorLock = false;

  // ----------------------------------------------------------
  // TRANG THAI BAN DAU
  // ----------------------------------------------------------

  digitalWrite(BUZZER_PIN, LOW);

  digitalWrite(PUMP_PIN, RELAY_OFF);
  digitalWrite(FAN_PIN, RELAY_OFF);

  digitalWrite(LED_YELLOW_PIN, LOW);
  digitalWrite(LED_RED_PIN, LOW);


  // ----------------------------------------------------------
  // LCD
  // ----------------------------------------------------------

  Wire.begin(SDA_LCD, SCL_LCD);

  lcd.init();
  lcd.backlight();

  lcd.clear();

  lcd.setCursor(0, 0);
  lcd.print("DANG KHOI DONG");

  lcd.setCursor(0, 1);
  lcd.print("Bao chay RFID");

  // ----------------------------------------------------------
  // RFID
  // ----------------------------------------------------------

  // Khoi tao SPI dung chung cho ca hai RC522.
  // Moi dau doc co chan SS rieng, RST dung chung GPIO9.
  SPI.begin(SCK_PIN, MISO_PIN, MOSI_PIN);

  pinMode(SS_PIN_1, OUTPUT);
  pinMode(SS_PIN_2, OUTPUT);
  digitalWrite(SS_PIN_1, HIGH);
  digitalWrite(SS_PIN_2, HIGH);

  rfid1.PCD_Init();
  delay(50);
  rfid2.PCD_Init();
  delay(50);

  byte version1 = rfid1.PCD_ReadRegister(rfid1.VersionReg);
  byte version2 = rfid2.PCD_ReadRegister(rfid2.VersionReg);

  Serial.print("RFID1 VersionReg: 0x");
  Serial.println(version1, HEX);
  if (version1 == 0x00 || version1 == 0xFF) {
    Serial.println("CANH BAO: RFID1 khong giao tiep duoc!");
  } else {
    Serial.println("RFID1 da khoi tao.");
  }

  Serial.print("RFID2 VersionReg: 0x");
  Serial.println(version2, HEX);
  if (version2 == 0x00 || version2 == 0xFF) {
    Serial.println("CANH BAO: RFID2 khong giao tiep duoc!");
  } else {
    Serial.println("RFID2 da khoi tao.");
  }

  // ----------------------------------------------------------
  // WIFI PORTAL + BLYNK
  // ----------------------------------------------------------

  // Nếu chưa lưu Wi-Fi, ESP32 phát AP tên ESP32-XXXX.
  // Kết nối AP đó rồi mở http://192.168.4.1 để chọn Wi-Fi.
  // Không chờ Wi-Fi tại setup để phần báo cháy vẫn khởi động độc lập.
  WiFi.setAutoReconnect(true);
  wifiConfig.begin();
  Blynk.config(BLYNK_AUTH_TOKEN, "blynk.cloud", 80);
  Serial.println("Wi-Fi portal/Blynk da khoi tao; bao chay van chay khi offline.");

  // Kiem tra cache Blynk moi 200 ms. V1/V2 gui moi 2 giay;
  // cac widget trang thai chi gui khi co thay doi.
  blynkTimer.setInterval(200L, sendBlynkData);
  blynkTimer.setInterval(300L, checkBlynkAlarmEvents);

  // ----------------------------------------------------------
  // MQ-2 can thoi gian on dinh
  // ----------------------------------------------------------

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("MQ-2 DANG ON DINH");
  lcd.setCursor(0, 1);
  lcd.print("Vui long cho...");

  delay(2000);

  currentState = readAlarmState();
  lastState = (AlarmState)-1;

  showNormalLCD();

  Serial.println("HE THONG DA KHOI DONG.");
}

// ============================================================
// 23. LOOP
// ============================================================

void loop() {

  // Firebase dung chung Wi-Fi do wifiConfig quan ly.
  // Khong goi WiFi.begin va khong cho ket noi Firebase tai setup().
  firebaseBegin();
  if (firebaseInitialized) {
    firebaseApp.loop();

    // Dong bo du lieu hai chieu voi web (khong block).
    firebaseSyncLoop();

    // Bao trang thai xac thuc Firebase mot lan.
    if (firebaseApp.ready() && !firebaseReady) {
      firebaseReady = true;
      Serial.println("[Firebase] XAC THUC THANH CONG - SAN SANG.");
    }
  }

  // Xử lý web cấu hình Wi-Fi; hàm này không chặn xử lý cảm biến.
  wifiConfig.run();

  // ----------------------------------------------------------
  // 1. BAO CHAY DUOC UU TIEN CAO NHAT
  // ----------------------------------------------------------

  handleAlarm();

  // Timer dong cua sau quet RFID (khong block loop).
  // Neu co bao dong, handleAlarm() se huy timer va giu cua mo.
  handleRFIDDoorTimer();

  // Bao dam lenh thu cong chi tac dong khi an toan.
  // Khi co lua/khoi, handleAlarm/updateActuators giu quyen uu tien.
  if (currentState == SAFE && manualMode) {
    applyManualOutputs();
  }

  // ----------------------------------------------------------
  // 1B. BLYNK - xu ly nhanh, khong chan he thong neu mat mang
  // ----------------------------------------------------------
  if (WiFi.status() == WL_CONNECTED) {
    if (!Blynk.connected() && millis() - lastBlynkConnectAttempt >= 10000) {
      lastBlynkConnectAttempt = millis();
      Serial.println("Dang thu ket noi Blynk Cloud...");
      if (Blynk.connect(250)) Serial.println("Blynk da ket noi.");
      else Serial.println("Blynk chua ket noi; he thong bao chay van tiep tuc.");
    }
    if (Blynk.connected()) Blynk.run();
  }
  blynkTimer.run();

  // ----------------------------------------------------------
  // 2. RFID
  // ----------------------------------------------------------

  // Doc RFID nhanh, khong can cho 500 ms
  readUID(rfid1, "RFID1", lastCardTime1);
  readUID(rfid2, "RFID2", lastCardTime2);

  // ----------------------------------------------------------
  // 3. Nut VAO/RA
  // ----------------------------------------------------------


  // ----------------------------------------------------------
  // 4. WIFI
  // ----------------------------------------------------------

  handleWiFi();

  // ----------------------------------------------------------
  // 5. Nap danh sach tu Google Sheets
  // ----------------------------------------------------------

  if (
    WiFi.status() == WL_CONNECTED &&
    !sheetLoaded &&
    (lastSheetReadAttempt == 0 || millis() - lastSheetReadAttempt >= SHEET_READ_INTERVAL_MS)
  ) {

    lastSheetReadAttempt = millis();

    if (readDataSheet()) {
      sheetLoaded = true;
      Serial.println("RFID SAN SANG - CO THE QUET THE.");
    } else {
      sheetLoaded = false;
      Serial.println("CHUA DOC DUOC DANH SACH - SE THU LAI SAU 10 GIAY.");
    }
  }

  // Neu mat WiFi sau khi da nap danh sach,
  // khi ket noi lai thi cho doc lai.
  if (WiFi.status() == WL_CONNECTED && !sheetLoaded) {

    // Cho phep lan thu tiep theo
  }

  if (WiFi.status() != WL_CONNECTED) {
    sheetLoaded = false;
  }

  // ----------------------------------------------------------
  // 6. Cap nhat LCD so nguoi khi khong co bao dong
  // ----------------------------------------------------------

  static int lastPeopleShown = -1;
  static bool previousAlarm = false;

  bool alarmActive = (currentState != SAFE);

  if (!alarmActive) {

    if (
      lastPeopleShown != peopleInsideCount ||
      previousAlarm
    ) {

      showNormalLCD();

      lastPeopleShown = peopleInsideCount;
    }

  }

  previousAlarm = alarmActive;

  // ----------------------------------------------------------
  // 7. Nho nhuong CPU
  // ----------------------------------------------------------

  delay(5);
}