#include <WiFi.h>
#include <Firebase_ESP_Client.h>
#include <DHT.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <WiFiUdp.h>
#include <NTPClient.h>

#include "addons/TokenHelper.h"
#include "addons/RTDBHelper.h"

// ================= WIFI & FIREBASE =================
#define WIFI_SSID "BenSS" 
#define WIFI_PASSWORD "bennnnn04"

#define API_KEY "AIzaSyAoBX-mYLonbq5a01WQnK0sHtlivJs-wWY"
#define DATABASE_URL "https://greenhouse-f7dfe-default-rtdb.firebaseio.com/"

#define USER_EMAIL "admin@gmail.com"
#define USER_PASSWORD "123456a@"

// ================= PIN ESP32 =================
#define RELAY_PUMP  26
#define RELAY_FAN   25
#define RELAY_LIGHT 33

#define DHT_PIN  15
#define DHT_TYPE DHT11

#define SOIL_PIN 34

// ================= CẤU HÌNH LOGIC RELAY =================
// Relay Đỏ (Bơm, Quạt): Active-HIGH
#define RED_RELAY_ON   HIGH
#define RED_RELAY_OFF  LOW

// Relay Xanh (Đèn): Active-LOW
#define GREEN_RELAY_ON  LOW
#define GREEN_RELAY_OFF HIGH

// ================= CẢM BIẾN ĐẤT & NGƯỠNG =================
const int SOIL_DRY = 4095;
const int SOIL_WET = 0;

const int SOIL_LIMIT = 40;       // Đất < 40% bật bơm
const float TEMP_LIMIT = 35.0;   // Nhiệt độ > 35°C bật quạt

// ================= OBJECTS =================
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

DHT dht(DHT_PIN, DHT_TYPE);
LiquidCrystal_I2C lcd(0x27, 16, 2);
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", 7 * 3600, 60000);

// ================= BIẾN TOÀN CỤC =================
unsigned long lastSensorTime = 0;
unsigned long lastControlTime = 0;

int soilPercent = 0;
float temp = 0.0;
float hum = 0.0;

bool autoMode = false;
bool pumpState = false;
bool fanState = false;
bool lightState = false;

String selectedPlant = "";

// ================= HÀM ĐIỀU KHIỂN RELAY =================
void setRelay(int pin, bool state) {
  if (pin == RELAY_PUMP || pin == RELAY_FAN) {
    digitalWrite(pin, state ? RED_RELAY_ON : RED_RELAY_OFF);
  } 
  else if (pin == RELAY_LIGHT) {
    digitalWrite(pin, state ? GREEN_RELAY_ON : GREEN_RELAY_OFF);
  }
}

// ================= HÀM KHỞI TẠO FIREBASE =================
void initFirebaseData() {
  if (!Firebase.ready()) return;

  if (!Firebase.RTDB.getBool(&fbdo, "/iot/auto_mode")) {
    Firebase.RTDB.setBool(&fbdo, "/iot/auto_mode", false);
    autoMode = false;
  } else autoMode = fbdo.boolData();

  if (!Firebase.RTDB.getBool(&fbdo, "/iot/pump")) {
    Firebase.RTDB.setBool(&fbdo, "/iot/pump", false);
    pumpState = false;
  } else pumpState = fbdo.boolData();

  if (!Firebase.RTDB.getBool(&fbdo, "/iot/fan")) {
    Firebase.RTDB.setBool(&fbdo, "/iot/fan", false);
    fanState = false;
  } else fanState = fbdo.boolData();

  if (!Firebase.RTDB.getBool(&fbdo, "/iot/light")) {Firebase.RTDB.setBool(&fbdo, "/iot/light", false);
    lightState = false;
  } else lightState = fbdo.boolData();

  if (!Firebase.RTDB.getString(&fbdo, "/iot/soil_status")) {
    Firebase.RTDB.setString(&fbdo, "/iot/soil_status", "Dang tai...");
  }

  if (!Firebase.RTDB.getString(&fbdo, "/iot/selected_plant")) {
    Firebase.RTDB.setString(&fbdo, "/iot/selected_plant", "Chon loai cay...");
  }

  setRelay(RELAY_PUMP, pumpState);
  setRelay(RELAY_FAN, fanState);
  setRelay(RELAY_LIGHT, lightState);

  Serial.println("Da khoi tao du lieu Firebase ban dau");
}

// ================= SETUP =================
void setup() {
  Serial.begin(115200);

  // LCD
  Wire.begin(21, 22);
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("GreenHouse IoT");
  lcd.setCursor(0, 1);
  lcd.print("Starting...");

  // CHỐNG NHIỄU KHỞI ĐỘNG: Cấu hình mặc định
  pinMode(RELAY_PUMP, OUTPUT);
  pinMode(RELAY_FAN, OUTPUT);
  pinMode(RELAY_LIGHT, OUTPUT);
  
  digitalWrite(RELAY_PUMP, RED_RELAY_OFF);
  digitalWrite(RELAY_FAN, RED_RELAY_OFF);
  digitalWrite(RELAY_LIGHT, GREEN_RELAY_OFF);

  // Sensor
  pinMode(SOIL_PIN, INPUT);
  dht.begin();

  // WiFi
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi Connected!");
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("WiFi OK");
  delay(1000);

  // Firebase
  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  auth.user.email = USER_EMAIL;
  auth.user.password = USER_PASSWORD;
  config.token_status_callback = tokenStatusCallback;
  fbdo.setResponseSize(4096);

  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);

  // Time
  timeClient.begin();

  unsigned long startWait = millis();
  while (!Firebase.ready() && millis() - startWait < 10000) {
    delay(200);
  }

  initFirebaseData();
}

// ================= LOOP =================
void loop() {
  bool fbReady = Firebase.ready();

  // 1. ĐỌC LỆNH TỪ APP MỖI 1 GIÂY
  if (fbReady && millis() - lastControlTime > 1000) {
    lastControlTime = millis();

    if (Firebase.RTDB.getBool(&fbdo, "/iot/auto_mode")) {
      autoMode = fbdo.boolData();
    }
    if (Firebase.RTDB.getString(&fbdo, "/iot/selected_plant")) {
      selectedPlant = fbdo.stringData();
    }

    if (!autoMode) {
      if (Firebase.RTDB.getBool(&fbdo, "/iot/pump")) {
        pumpState = fbdo.boolData();
        setRelay(RELAY_PUMP, pumpState);
      }
      if (Firebase.RTDB.getBool(&fbdo, "/iot/fan")) {
        fanState = fbdo.boolData();
        setRelay(RELAY_FAN, fanState);
      }
      if (Firebase.RTDB.getBool(&fbdo, "/iot/light")) {
        lightState = fbdo.boolData();
        setRelay(RELAY_LIGHT, lightState);
      }
    }
  }

  // 2. ĐỌC CẢM BIẾN MỖI 5 GIÂY VÀ XỬ LÝ AUTO MODE
  if (millis() - lastSensorTime > 5000) {
    lastSensorTime = millis();
    timeClient.update();

    // Đọc DHT11
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    if (!isnan(t) && !isnan(h)) {
      temp = t;
      hum = h;
    }

    // Đọc độ ẩm đất
    int soilRaw = analogRead(SOIL_PIN);
    soilPercent = map(soilRaw, SOIL_DRY, SOIL_WET, 0, 100);
    soilPercent = constrain(soilPercent, 0, 100);

    String soilStt = (soilPercent < SOIL_LIMIT) ? "Dat Kho (Tuoi ngay)" : "Dat Am (Tot)";

    // AUTO MODE
    if (autoMode) {
      pumpState = (soilPercent < SOIL_LIMIT);
      setRelay(RELAY_PUMP, pumpState);

      fanState = (temp > TEMP_LIMIT);
      setRelay(RELAY_FAN, fanState);

      int hr = timeClient.getHours();
      lightState = (hr >= 18 || hr < 6);
      setRelay(RELAY_LIGHT, lightState);

      if (fbReady) {
        Firebase.RTDB.setBoolAsync(&fbdo, "/iot/pump", pumpState);
        Firebase.RTDB.setBoolAsync(&fbdo, "/iot/fan", fanState);
        Firebase.RTDB.setBoolAsync(&fbdo, "/iot/light", lightState);
      }
    }

    // GỬI CẢM BIẾN LÊN FIREBASE
    if (fbReady) {
      Firebase.RTDB.setFloatAsync(&fbdo, "/iot/temperature", temp);
      Firebase.RTDB.setFloatAsync(&fbdo, "/iot/humidity", hum);
      Firebase.RTDB.setIntAsync(&fbdo, "/iot/soil_moisture", soilPercent);
      Firebase.RTDB.setStringAsync(&fbdo, "/iot/soil_status", soilStt);
    }

    // SERIAL DEBUG
    Serial.printf("Auto: %s | Pump: %s | Fan: %s | Light: %s | T: %.1f | H: %.1f | Soil: %d%%\n", 
                  autoMode ? "ON" : "OFF", 
                  pumpState ? "ON" : "OFF", 
                  fanState ? "ON" : "OFF", 
                  lightState ? "ON" : "OFF", 
                  temp, hum, soilPercent);

    // LCD
    lcd.setCursor(0, 0);
    lcd.printf("T:%dC H:%d%%   ", (int)temp, (int)hum);
    lcd.setCursor(0, 1);
    String timeStr = timeClient.getFormattedTime().substring(0, 5);
    lcd.printf("D:%d%% %s   ", soilPercent, timeStr.c_str());
  }
}