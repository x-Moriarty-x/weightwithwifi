// mao ni ang code sa esp

#include <ESP8266WiFi.h>
#include <Firebase_ESP_Client.h>
#include <EEPROM.h>
#include "HX711.h"

// ─── WiFi Credentials ──────────────────────────────
#define WIFI_SSID "Dongpal 2G"
#define WIFI_PASSWORD "Bayuds2024"

// ─── Firebase Project Credentials ──────────────────
#define API_KEY "AIzaSyA8Ln4PMiKmk7msvyM6iKGUbNXFs_h19U8"
#define DATABASE_URL "https://gradifier-aee7a-default-rtdb.asia-southeast1.firebasedatabase.app/"

// ─── Load Cell Pins ────────────────────────────────
#define LOADCELL_DOUT_PIN D4  // GPIO2
#define LOADCELL_SCK_PIN D5   // GPIO14

// ─── Calibration and weight variables ──────────────
float balancePt[5] = {0, 0, 0, 0, 0};
int currentPlate = 1;
bool testWeight = false;
float ZERO_OFFSET = 0.0;
float SCALE_FACTOR = 1.0;
const float BALANCE_PT_OFFSET[5] = {862.63, 862.63, 862.63, 862.63, 862.63};
bool calibrated = false;

HX711 scale;

// ─── Firebase Objects ─────────────────────────────
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

unsigned long lastSyncTime = 0;
const unsigned long SYNC_INTERVAL = 500;
const float BASE_TARE_WEIGHT = 912.88; 

void setup() {
  Serial.begin(115200);
  delay(100);
  
  Serial.println("\n\nESP8266 Load Cell with Firebase");
  
  // Initialize EEPROM
  EEPROM.begin(512);
  delay(500);
  
  // Connect WiFi
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected!");
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
  
  // Firebase setup
  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  
  if (Firebase.signUp(&config, &auth, "", "")) {
    Serial.println("Firebase signUp successful");
  } else {
    Serial.printf("Firebase signUp failed: %s\n", config.signer.signupError.message.c_str());
  }
  
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);
  
  // Initialize load cell
  initLoadCell();
  
  Serial.println("Setup complete");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi disconnected, attempting to reconnect...");
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    delay(5000);
    return;
  }
  
  if (millis() - lastSyncTime >= SYNC_INTERVAL) {
    lastSyncTime = millis();
    syncDataToFirebase();
  }
  
  if (Serial.available()) {
    handleSerialCommand();
  }
  
  delay(100);
  yield();
}

void clearEEPROM() {
  for (int i = 0; i < 512; i++) {
    EEPROM.write(i, 0);
  }
  EEPROM.commit();
  ZERO_OFFSET = 0.0;
  SCALE_FACTOR = 1.0;
  calibrated = false;
  Serial.println("EEPROM cleared, calibration reset");
}

void clearBalancePt(int plate) {
  if (plate < 1 || plate > 5) {
    Serial.println("Error: Plate must be 1-5");
    return;
  }
  int offset = sizeof(float) * 2 + (plate - 1) * sizeof(float);
  float zero = 0.0;
  EEPROM.put(offset, zero);
  EEPROM.commit();
  balancePt[plate - 1] = 0.0;
  Serial.println("balancePt[" + String(plate) + "] cleared to 0.0");
}

void saveBalancePts() {
  int offset = sizeof(float) * 2;
  for (int i = 0; i < 5; i++) {
    EEPROM.put(offset + i * sizeof(float), balancePt[i]);
  }
  EEPROM.commit();
  Serial.println("balancePt values saved to EEPROM");
}

void loadBalancePts() {
  int offset = sizeof(float) * 2;
  for (int i = 0; i < 5; i++) {
    EEPROM.get(offset + i * sizeof(float), balancePt[i]);
    if (isnan(balancePt[i]) || balancePt[i] == 0.0) {
      balancePt[i] = 0.0;
    }
  }
}

void initLoadCell() {
  scale.begin(LOADCELL_DOUT_PIN, LOADCELL_SCK_PIN);
  int retries = 5;
  while (!scale.is_ready() && retries > 0) {
    Serial.println("(initialize) HX711 not found, retrying...");
    delay(1000);
    retries--;
  }
  if (!scale.is_ready()) {
    Serial.println("HX711 failed to initialize. Halting.");
    while (true);
  }
  firstInitLoad();
  Serial.println("Load cell initialized");
}

void firstInitLoad() {
  loadCalibration();
  loadBalancePts();
  scale.tare(20);
  balancePt[currentPlate - 1] = weightValAvg();
  delay(1000);
  Serial.println("ready");
}

void saveCalibration(float zeroOffset, float scaleFactor) {
  if (isnan(zeroOffset) || isnan(scaleFactor) || scaleFactor > 0.02 || scaleFactor < 0.00005) {
    Serial.println("Error: Invalid calibration values, not saving. ZERO_OFFSET=" + String(zeroOffset, 2) + ", SCALE_FACTOR=" + String(scaleFactor, 6));
    calibrated = false;
    return;
  }
  int retries = 3;
  bool writeSuccess = false;
  while (retries > 0 && !writeSuccess) {
    EEPROM.put(0, zeroOffset);
    EEPROM.put(sizeof(float), scaleFactor);
    EEPROM.commit();
    float tempZeroOffset, tempScaleFactor;
    EEPROM.get(0, tempZeroOffset);
    EEPROM.get(sizeof(float), tempScaleFactor);
    if (tempZeroOffset == zeroOffset && tempScaleFactor == scaleFactor) {
      writeSuccess = true;
      ZERO_OFFSET = zeroOffset;
      SCALE_FACTOR = scaleFactor;
      calibrated = true;
      Serial.println("Calibration saved to EEPROM: ZERO_OFFSET=" + String(zeroOffset, 2) + ", SCALE_FACTOR=" + String(scaleFactor, 6));
    } else {
      Serial.println("EEPROM write attempt " + String(4 - retries) + " failed. Retrying...");
      retries--;
      delay(100);
    }
  }
  if (!writeSuccess) {
    Serial.println("Error: EEPROM write verification failed after 3 attempts. ZERO_OFFSET=" + String(zeroOffset, 2) + ", SCALE_FACTOR=" + String(scaleFactor, 6));
    calibrated = false;
  }
}

void loadCalibration() {
  EEPROM.get(0, ZERO_OFFSET);
  EEPROM.get(sizeof(float), SCALE_FACTOR);
  if (isnan(ZERO_OFFSET) || isnan(SCALE_FACTOR) || ZERO_OFFSET == 0.0 || SCALE_FACTOR == 0.0 || SCALE_FACTOR > 0.02 || SCALE_FACTOR < 0.00005) {
    Serial.println("No valid calibration in EEPROM, using defaults.");
    ZERO_OFFSET = 0.0;
    SCALE_FACTOR = 1.0;
    calibrated = false;
  } else {
    calibrated = true;
    Serial.println("Calibration loaded: ZERO_OFFSET=" + String(ZERO_OFFSET, 2) + ", SCALE_FACTOR=" + String(SCALE_FACTOR, 6));
  }
}

float convertToWeight(long raw) {
  return (raw - ZERO_OFFSET) * SCALE_FACTOR;
}

float weightValAvg() {
  delay(300);  // Reduced from 1000ms
  long readings[5];  // Reduced from 10 to 5
  for (int i = 0; i < 5; i++) {
    if (!scale.is_ready()) {
      delay(50);
    }
    readings[i] = scale.get_value();
    delay(5);  // Reduced from 10ms
  }
  sort(readings, 5);
  long raw = readings[2];  // Median of 5
  scale.power_down();
  delay(50);
  scale.power_up();
  return convertToWeight(raw);
}

void sort(long arr[], int n) {
  for (int i = 0; i < n - 1; i++) {
    for (int j = 0; j < n - i - 1; j++) {
      if (arr[j] > arr[j + 1]) {
        long temp = arr[j];
        arr[j] = arr[j + 1];
        arr[j + 1] = temp;
      }
    }
    yield();  // Feed watchdog
  }
}

void waitForUserConfirmation() {
  Serial.println("Press 'y' to continue...");
  unsigned long timeout = millis() + 60000;  // 60 second timeout
  while (millis() < timeout) {
    if (Serial.available() && Serial.read() == 'y') {
      return;
    }
    delay(100);
    yield();  // Feed watchdog
  }
  Serial.println("Timeout - calibration cancelled");
}

float calculateScaleFactor() {
  float knownWeight = 978.0;
  long zeroOffset = scale.read_average(10);
  Serial.println("Zero offset raw: " + String(zeroOffset));
  Serial.print("Place weight: "); Serial.println(knownWeight);
  waitForUserConfirmation();
  long reading = scale.read_average(10);
  float rawDiff = reading - zeroOffset;
  float scaleFactor = knownWeight / rawDiff;
  Serial.print("Raw reading for ");
  Serial.print(knownWeight);
  Serial.print("g: ");
  Serial.println(reading);
  Serial.print("Raw difference: ");
  Serial.println(rawDiff);
  Serial.print("Calculated scale factor: ");
  Serial.println(scaleFactor, 6);
  return scaleFactor;
}

void calibrateWeight1(int plate) {
  if (plate < 1 || plate > 5) {
    Serial.println("Error: Plate must be 1-5");
    return;
  }
  if (!scale.is_ready()) {
    Serial.println("HX711 not found.");
    return;
  }
  Serial.println("Taring for plate " + String(plate) + "... Remove all weights (leave plate)");
  waitForUserConfirmation();
  scale.tare(20);
  long zeroOffset = scale.read_average(10);
  Serial.println("Calculated ZERO_OFFSET: " + String(zeroOffset));
  Serial.println("Calculating SCALE_FACTOR with single weight...");
  float scaleFactor = calculateScaleFactor();
  if (scaleFactor > 0.02 || scaleFactor < 0.00005) {
    Serial.println("Error: Invalid SCALE_FACTOR: " + String(scaleFactor, 6));
    calibrated = false;
    return;
  }
  Serial.println("Final ZERO_OFFSET: " + String(zeroOffset));
  Serial.println("Final SCALE_FACTOR: " + String(scaleFactor, 6));
  saveCalibration(zeroOffset, scaleFactor);
  if (!calibrated) {
    Serial.println("Calibration save failed. Please retry.");
    return;
  }
  Serial.println("Setting balancePt for plate " + String(plate) + "... Remove all weights (leave plate)");
  waitForUserConfirmation();
  balancePt[plate - 1] = weightValAvg();
  saveBalancePts();
  currentPlate = plate;
  Serial.println("New balancePt for plate " + String(plate) + " (g): " + String(balancePt[plate - 1], 2));
  Serial.println("Calibration complete for plate " + String(plate));
}

void printCalibration() {
  Serial.println("ZERO_OFFSET: " + String(ZERO_OFFSET, 2));
  Serial.println("SCALE_FACTOR: " + String(SCALE_FACTOR, 6));
  Serial.println("calibrated: " + String(calibrated));
  for (int i = 0; i < 5; i++) {
    Serial.println("balancePt[" + String(i + 1) + "] (g): " + String(balancePt[i], 2));
    Serial.println("BALANCE_PT_OFFSET[" + String(i + 1) + "] (g): " + String(BALANCE_PT_OFFSET[i], 2));
  }
}

void syncDataToFirebase() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi not connected, skipping sync");
    return;
  }
  
  float currentWeight = weightValAvg();
  
  // Subtract the base tare weight
  float adjustedWeight = currentWeight - BASE_TARE_WEIGHT;
  
  // Ensure weight doesn't go negative
  if (adjustedWeight < 0) {
    adjustedWeight = 0;
  }
  
  if (Firebase.RTDB.setFloat(&fbdo, "Weight", adjustedWeight)) {
    Serial.println("Raw weight: " + String(currentWeight, 2) + "g");
    Serial.println("Adjusted weight synced to Firebase: " + String(adjustedWeight, 2) + "g");
  } else {
    Serial.println("Failed to update weight: " + fbdo.errorReason());
  }
  
  yield();
}

void handleSerialCommand() {
  String command = Serial.readStringUntil('\n');
  command.trim();
  command.toLowerCase();
  
  if (command == "cal1") {
    calibrateWeight1(1);
  } else if (command == "cal2") {
    calibrateWeight1(2);
  } else if (command == "cal3") {
    calibrateWeight1(3);
  } else if (command == "cal4") {
    calibrateWeight1(4);
  } else if (command == "cal5") {
    calibrateWeight1(5);
  } else if (command == "info") {
    printCalibration();
  } else if (command == "clear") {
    clearEEPROM();
  } else if (command == "weight") {
    float w = weightValAvg();
    Serial.println("Current weight: " + String(w, 2) + "g");
  } else if (command == "sync") {
    syncDataToFirebase();
  } else if (command.startsWith("plate")) {
    int plate = command[5] - '0';
    if (plate >= 1 && plate <= 5) {
      currentPlate = plate;
      Serial.println("Plate set to: " + String(plate));
    }
  } else {
    Serial.println("Commands: cal1-5, info, clear, weight, sync, plate[1-5]");
  }
}