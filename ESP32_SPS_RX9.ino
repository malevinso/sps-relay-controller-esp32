#include <esp_now.h>
#include <WiFi.h>
#include <string.h>



const int relay_pins[7] = { 1, 2, 3, 4, 5, 6 };
int relayStates[7] = { 0, 0, 0, 0, 0, 0, 0 };

HardwareSerial RelayLink(1);
static const int LINK_RX = 44;  // Connect to ESP32 RELAY_UART_TX (17)
static const int LINK_TX = 43;  // Connect to ESP32 RELAY_UART_RX (18)
static const uint32_t LINK_BAUD = 115200;

typedef struct struct_update {
  int state[6];
} struct_update;


typedef struct struct_message {
  int channel;
  bool state;
} struct_message;

struct_update myData;
esp_now_peer_info_t peerInfo;

volatile bool sendStatusReady = false;
volatile esp_now_send_status_t lastSendStatus = ESP_NOW_SEND_FAIL;

struct_message latestData;
volatile bool newDataReady = false;
portMUX_TYPE dataMux = portMUX_INITIALIZER_UNLOCKED;

uint8_t targetAddress[] = { 0x10, 0x20, 0xBA, 0x4D, 0x39, 0x70 };
//uint8_t targetAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

//10:20:BA:4D:39:70
const uint8_t ESPNOW_CHANNEL = 1;  // Set to match RX Channel printed at boot

void sendData() {

  if (sendStatusReady) {
    sendStatusReady = false;
    Serial.print("Last Packet Send Status:\t");
    Serial.println(lastSendStatus == ESP_NOW_SEND_SUCCESS ? "Delivery Success" : "Delivery Fail");
  }

  memset(&myData, 0, sizeof(myData));
  //snprintf(myData.a, sizeof(myData.a), "%s", "Arduino Nano ESP32");

  for (int x = 0; x < 6; x++) {
    delay(100);
    Serial.println(digitalRead(relay_pins[x]));
    myData.state[x] = digitalRead(relay_pins[x]);
  }

  esp_err_t result = esp_now_send(targetAddress, (uint8_t*)&myData, sizeof(myData));
  Serial.println(result == ESP_OK ? "Sending confirmed" : "Sending error");
}

void setAll(int state) {
  for (int x = 0; x < 6; x++) {
    delay(100);
    digitalWrite(relay_pins[x], state);
    relayStates[x] = state;
  }
}

void OnDataRecv(const esp_now_recv_info_t* info, const uint8_t* incomingData, int len) {
  if (len != sizeof(struct_message)) {
    return;
  }

  portENTER_CRITICAL_ISR(&dataMux);
  memcpy(&latestData, incomingData, sizeof(struct_message));
  newDataReady = true;
  portEXIT_CRITICAL_ISR(&dataMux);
}

String rxLine;
void printStatesToConsole(const char* tag) {
  Serial.printf("[%s] relayStates = [%d, %d, %d, %d, %d, %d]\n",
                tag,
                relayStates[0], relayStates[1], relayStates[2],
                relayStates[3], relayStates[4], relayStates[5]);
}

void sendStateLine() {

  RelayLink.printf("STATE %d,%d,%d,%d,%d,%d\n",
                   relayStates[0], relayStates[1], relayStates[2],
                   relayStates[3], relayStates[4], relayStates[5]);
}

bool parseSixBits(const String& csv, int out[6]) {
  int count = 0;
  int start = 0;
  while (count < 6 && start <= (int)csv.length()) {
    int comma = csv.indexOf(',', start);
    String token = (comma == -1) ? csv.substring(start) : csv.substring(start, comma);
    token.trim();
    if (token != "0" && token != "1") return false;
    out[count++] = token.toInt();
    if (comma == -1) break;
    start = comma + 1;
  }
  return count == 6;
}

void handleCommand(String cmd) {
  cmd.trim();
  if (cmd.length() == 0) return;

  if (cmd == "GET") {


    for (int x = 0; x < 6; x++) {
      relayStates[x] = digitalRead(relay_pins[x]);
    }

    printStatesToConsole("GET");
    sendStateLine();


    return;
  }

  if (cmd.startsWith("SET ")) {
    int parsed[6];
    if (!parseSixBits(cmd.substring(4), parsed)) {
      RelayLink.print("ERR\n");
      Serial.printf("[SET ERR] Bad payload: %s\n", cmd.c_str());
      return;
    }

    for (int i = 0; i < 6; i++) {
      relayStates[i] = parsed[i];
    }

    // Optional: mirror to real GPIO pins here when ready.

    for (int x = 0; x < 6; x++) {

      digitalWrite(relay_pins[x], relayStates[x]);
    }

    sendData();
    printStatesToConsole("SET");
    RelayLink.print("OK\n");
    return;
  }

  if (cmd.startsWith("CHAN 6")) {

    int comma = cmd.indexOf(',', 0);
    String token = cmd.substring(comma + 1);
    int state = token.toInt();

    Serial.print("Chan 6 Token: ");
    Serial.println(token);
    Serial.print("Chan 6 State: ");
    Serial.println(state);

    setAll(state);
    sendData();
    RelayLink.print("OK\n");
    return;
  }

  RelayLink.print("ERR\n");
  Serial.printf("[UNKNOWN] %s\n", cmd.c_str());
}

void OnDataSent(const wifi_tx_info_t* info, esp_now_send_status_t status) {
  lastSendStatus = status;
  sendStatusReady = true;
}

void setup() {
  Serial.begin(115200);

  RelayLink.begin(LINK_BAUD, SERIAL_8N1, LINK_RX, LINK_TX);

  unsigned long start = millis();
  while (!Serial && (millis() - start < 3000)) {
    delay(10);
  }
  Serial.println("Serial ready");

  for (int x = 0; x < 6; x++) {
    pinMode(relay_pins[x], OUTPUT);
  }

  WiFi.mode(WIFI_STA);

  if (esp_now_init() != ESP_OK) {
    Serial.println("Error initializing ESP-NOW");
    return;
  }

  memcpy(peerInfo.peer_addr, targetAddress, 6);
  peerInfo.channel = ESPNOW_CHANNEL;  // 0 = current channel, or match your RX/AP channel
  peerInfo.encrypt = false;

  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
    Serial.println("Failed to add peer");
    return;
  }

  esp_now_register_send_cb(OnDataSent);
  esp_now_register_recv_cb(OnDataRecv);

  Serial.print("RX MAC: ");
  Serial.println(WiFi.macAddress());
  Serial.print("RX Channel: ");
  Serial.println(WiFi.channel());
  Serial.println("Setup Complete");
}

void loop() {

if (sendStatusReady) {
    sendStatusReady = false;
    Serial.print("Last Packet Send Status:\t");
    Serial.println(lastSendStatus == ESP_NOW_SEND_SUCCESS ? "Delivery Success" : "Delivery Fail");
  }

  while (RelayLink.available()) {
    char c = (char)RelayLink.read();
    if (c == '\n') {
      handleCommand(rxLine);
      rxLine = "";
    } else if (c != '\r') {
      rxLine += c;
    }
  }

  if (!newDataReady) {
    return;
  }

  struct_message snapshot;
  portENTER_CRITICAL(&dataMux);
  memcpy(&snapshot, &latestData, sizeof(struct_message));
  newDataReady = false;
  portEXIT_CRITICAL(&dataMux);

  Serial.println("Data Recived Debug...");
  Serial.print("Channel: ");
  Serial.println(snapshot.channel);

  Serial.print("State: ");
  Serial.println(snapshot.state);
  Serial.println();

  if (snapshot.channel == 6) {
    setAll(snapshot.state);
  } else {

    digitalWrite(relay_pins[snapshot.channel], snapshot.state);
  }
}
