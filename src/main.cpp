#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ESP32Servo.h>

// Konfigurasi Jaringan Wi-Fi Virtual Wokwi
const char* ssid = "Wokwi-GUEST";
const char* password = "";

// Konfigurasi MQTT Broker Publik
const char* mqtt_server = "broker.hivemq.com";
const int mqtt_port = 1883;

// PENTING: Ubah DEVICE_ID ini dengan NIM / ID unik Anda
const String DEVICE_ID = "arm_iot_01";

WiFiClient espClient;
PubSubClient client(espClient);

// Deklarasi Objek Servo (0: Base, 1: Shoulder, 2: Elbow, 3: Gripper)
Servo servos[4];
const int servoPins[4] = {13, 14, 27, 26};

// Pin Input & Indikator
const int pinBtnHome = 32;
const int pinLimitSwitch = 33;
const int pinLedAlarm = 25;
const int pinLedStatus = 2;

// Variabel Sudut Aktual & Target (untuk Smooth Movement)
int currentAngle[4] = {90, 90, 90, 90};
int targetAngle[4]  = {90, 90, 90, 90};

// Variabel Status & Timing
bool limitTriggered = false;
bool lastLimitState = false;
bool lastBtnState = HIGH;
unsigned long lastStepTime = 0;
unsigned long lastTelemetryTime = 0;
const int stepInterval = 15; // Kecepatan gerak halus (ms per derajat)

void setup_wifi() {
  delay(10);
  Serial.println();
  Serial.print("Menghubungkan ke Wi-Fi: ");
  Serial.println(ssid);
  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\nWi-Fi Terhubung!");
  Serial.print("Alamat IP: ");
  Serial.println(WiFi.localIP());
}

// Mengirim sudut aktual ke Web Dashboard (Telemetri)
void publishTelemetry() {
  if (!client.connected()) return;
  String topic = "praktikum/" + DEVICE_ID + "/telemetry";
  String payload = "{\"base\":" + String(currentAngle[0]) +
                   ",\"shoulder\":" + String(currentAngle[1]) +
                   ",\"elbow\":" + String(currentAngle[2]) +
                   ",\"gripper\":" + String(currentAngle[3]) + "}";
  client.publish(topic.c_str(), payload.c_str());
}

// Mengirim status pengaman Limit Switch ke Web Dashboard
void publishLimitStatus(bool isLimit) {
  if (!client.connected()) return;
  String topic = "praktikum/" + DEVICE_ID + "/status/limit";
  String statusMsg = isLimit ? "LIMIT_REACHED" : "SAFE";
  client.publish(topic.c_str(), statusMsg.c_str());
  Serial.println("Status Limit dikirim: " + statusMsg);
}

// Callback saat menerima perintah dari Web Dashboard
void callback(char* topic, byte* payload, unsigned int length) {
  String topikStr = String(topic);
  String pesanStr = "";
  for (unsigned int i = 0; i < length; i++) {
    pesanStr += (char)payload[i];
  }

  // Tolak perintah gerak jika Limit Switch sedang aktif
  if (limitTriggered) {
    Serial.println("PERINTAH DITOLAK! Limit Switch sedang aktif.");
    publishLimitStatus(true);
    return;
  }

  int sudut = constrain(pesanStr.toInt(), 0, 180);
  Serial.print("Topik: ");
  Serial.print(topikStr);
  Serial.print(" | Target Sudut: ");
  Serial.println(sudut);

  if (topikStr.endsWith("/base")) {
    targetAngle[0] = sudut;
  } else if (topikStr.endsWith("/shoulder")) {
    targetAngle[1] = sudut;
  } else if (topikStr.endsWith("/elbow")) {
    targetAngle[2] = sudut;
  } else if (topikStr.endsWith("/gripper")) {
    targetAngle[3] = sudut;
  }
}

void reconnect() {
  while (!client.connected()) {
    digitalWrite(pinLedStatus, LOW);
    Serial.print("Menghubungkan ke MQTT Broker...");
    String clientId = "ESP32Arm-" + String(random(0xffff), HEX);

    if (client.connect(clientId.c_str())) {
      Serial.println("Terhubung!");
      digitalWrite(pinLedStatus, HIGH);

      // Subscribe ke seluruh sub-topik perintah menggunakan wildcard '#'
      String subTopic = "praktikum/" + DEVICE_ID + "/cmd/#";
      client.subscribe(subTopic.c_str());
      Serial.println("Subscribe ke: " + subTopic);

      // Kirim status awal saat pertama terhubung
      publishTelemetry();
      publishLimitStatus(limitTriggered);
    } else {
      Serial.print("Gagal, rc=");
      Serial.print(client.state());
      Serial.println(" mencoba lagi dalam 2 detik...");
      delay(2000);
    }
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(pinLedStatus, OUTPUT);
  pinMode(pinLedAlarm, OUTPUT);
  pinMode(pinBtnHome, INPUT_PULLUP);
  pinMode(pinLimitSwitch, INPUT_PULLUP);

  // Inisialisasi 4 Servo ke Posisi Awal (Home 90 derajat)
  for (int i = 0; i < 4; i++) {
    servos[i].attach(servoPins[i], 500, 2400);
    servos[i].write(currentAngle[i]);
  }

  setup_wifi();
  client.setServer(mqtt_server, mqtt_port);
  client.setCallback(callback);
}

void loop() {
  if (!client.connected()) {
    reconnect();
  }
  client.loop();

  // 1. Cek Status Limit Switch (Aktif LOW)
  limitTriggered = (digitalRead(pinLimitSwitch) == LOW);
  if (limitTriggered != lastLimitState) {
    lastLimitState = limitTriggered;
    digitalWrite(pinLedAlarm, limitTriggered ? HIGH : LOW);

    if (limitTriggered) {
      // Hentikan semua servo seketika di posisi saat ini
      for (int i = 0; i < 4; i++) {
        targetAngle[i] = currentAngle[i];
      }
      Serial.println("!!! PERINGATAN: LIMIT SWITCH TERPICU - SERVO DIHENTIKAN !!!");
    } else {
      Serial.println("Limit Switch dilepas - Sistem kembali normal.");
    }
    publishLimitStatus(limitTriggered);
    publishTelemetry();
  }

  // 2. Cek Push Button Home Position Lokal (Aktif LOW)
  bool btnState = digitalRead(pinBtnHome);
  if (btnState == LOW && lastBtnState == HIGH) {
    delay(50); // Debounce sederhana
    if (digitalRead(pinBtnHome) == LOW) {
      if (!limitTriggered) {
        Serial.println("Tombol HOME lokal ditekan -> Kembali ke 90 derajat.");
        for (int i = 0; i < 4; i++) {
          targetAngle[i] = 90;
        }
      } else {
        Serial.println("Tombol HOME diabaikan karena Limit Switch aktif!");
      }
    }
  }
  lastBtnState = btnState;

  // 3. Eksekusi Pergerakan Halus (Smooth Movement)
  unsigned long now = millis();
  if (!limitTriggered && (now - lastStepTime >= stepInterval)) {
    lastStepTime = now;
    bool moved = false;

    for (int i = 0; i < 4; i++) {
      if (currentAngle[i] < targetAngle[i]) {
        currentAngle[i]++;
        servos[i].write(currentAngle[i]);
        moved = true;
      } else if (currentAngle[i] > targetAngle[i]) {
        currentAngle[i]--;
        servos[i].write(currentAngle[i]);
        moved = true;
      }
    }

    // Kirim telemetri berkala saat bergerak atau tepat saat berhenti
    if (moved && (now - lastTelemetryTime >= 120)) {
      lastTelemetryTime = now;
      publishTelemetry();
    } else if (!moved && (now - lastTelemetryTime >= 1500)) {
      // Sinkronisasi berkala setiap 1.5 detik agar dashboard selalu akurat
      lastTelemetryTime = now;
      publishTelemetry();
    }
  }
}