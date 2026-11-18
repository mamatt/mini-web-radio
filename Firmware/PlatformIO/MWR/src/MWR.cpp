/**
 * Mini-Web Radio V1.3
 * ======================
 * Created by Allan Gallop
 * For Milton Keynes Hospital Radio
 */

#include <Arduino.h>
#include <SPIFFS.h>
#include <ESPmDNS.h>
#include "mwr_radio.h";
#include "mwr_config.h";

// Pin Definitions
#define I2S_DOUT 27
#define I2S_BCLK 26
#define I2S_LRC  25
#define I2S_GAIN 14
#define I2S_SD 12
#define LED_BATT 5
#define LED_WIFI 18
#define VOL 34
#define MODE_0 13
#define MODE_1 15
int VBATT = 33;

// WiFi failover timings
#define WIFI_CONNECT_TIMEOUT_MS 30000  // Boot: wait for connection before dropping to config mode
#define WIFI_FAILOVER_MS 300000        // Runtime: allow link-down for this long before dropping to config mode

// Initalise Libaries
MWConfig mConfig;
MWRadio mRadio;

// Initialise Battery Task
TaskHandle_t ChckBatTsk;

int mode = 0;   // Mode State
unsigned long noWifiSince = 0;  // millis() when the station link was last lost, 0 while connected

// Forward declarations
void flashLED(int LED, int SPEED);
void CheckBattery( void * _VBATT);
void WiFiStationDisconnected(arduino_event_id_t event, arduino_event_info_t info);
void enterConfigMode();
int getVolume();
void applyStation(String url);
void diagnoseStream(String url);

/**
 *  diagnoseStream
 *  -------------------------
 *  One-shot boot-time check of the active stream's reachability: DNS,
 *  plain TCP and TLS handshake, each reported separately so the failing
 *  layer is easy to spot on the serial console.
 */
void diagnoseStream(String url) {
  int p1 = url.indexOf("://");
  if (p1 < 0) { Serial.println("diag: bad url"); return; }
  String scheme = url.substring(0, p1);
  int p2 = url.indexOf('/', p1 + 3);
  String host = (p2 > 0) ? url.substring(p1 + 3, p2) : url.substring(p1 + 3);
  int port = (scheme == "https") ? 443 : 80;
  Serial.printf("diag: %s (port %d)\n", host.c_str(), port);

  // 1. DNS
  IPAddress ip;
  if (!WiFi.hostByName(host.c_str(), ip)) {
    Serial.println("diag: DNS FAILED");
    return;
  }
  Serial.printf("diag: DNS OK -> %s\n", ip.toString().c_str());

  // 2. Plain TCP
  WiFiClient tcpc;
  tcpc.setTimeout(10000);
  if (tcpc.connect(host.c_str(), port)) {
    Serial.println("diag: TCP OK");
    tcpc.stop();
  } else {
    Serial.println("diag: TCP FAILED");
    return;
  }

  // 3. TLS handshake (insecure, same as the audio library) — only for
  // https streams; an http stream speaks no TLS on port 80
  if (scheme != "https") {
    Serial.println("diag: TLS skipped (plain http stream)");
    return;
  }
  WiFiClientSecure tlsc;
  tlsc.setInsecure();
  tlsc.setTimeout(15000);
  if (tlsc.connect(host.c_str(), port)) {
    Serial.println("diag: TLS OK");
    tlsc.stop();
  } else {
    char errbuf[128] = {0};
    tlsc.lastError(errbuf, sizeof(errbuf));
    Serial.printf("diag: TLS FAILED (%s)\n", errbuf);
  }
}

/**
 *  applyStation
 *  -------------------------
 *  Hot-swaps the active stream after a station switch from the web config.
 *  Only applied while the radio is actually playing.
 */
void applyStation(String url) {
  if (mode) {
    Serial.println("Switching station: " + url);
    mRadio.setStation(url);
  }
}

/**
 *  enterConfigMode
 *  -------------------------
 *  Drops the device into configuration mode (access point + web config page)
 */
void enterConfigMode() {
  mode = 0;
  mConfig.apMode();
  // Block the main core until the config AP is up
  while (WiFi.status() != WL_CONNECTED){delay(500);}
  // Config AP is up: solid WiFi LED
  digitalWrite(LED_WIFI, HIGH);
  for(;;) { delay(1000); }
}

void setup() {
  // Start Serial for debugging
  Serial.begin(115200);
  // Print the MAC once for diagnostics (also usable to reach the web config)
  Serial.println("MAC: " + WiFi.macAddress());
  pinMode(LED_BATT,OUTPUT);
  pinMode(LED_WIFI,OUTPUT);

  // Start SPIFFS
  if (!SPIFFS.begin(true)) {
    Serial.println("An error has occurred while mounting SPIFFS");
  }
  Serial.println("SPIFFS mounted successfully");

  // Create Battery Task
  xTaskCreatePinnedToCore(CheckBattery,"ChckBatTsk",10000,(void*)&VBATT,0,&ChckBatTsk,NULL);

  // Hot-swap callback for stream switches from the web config
  mConfig.setApplyStationFn(applyStation);

  // Detect operating mode
  mode = mConfig.detectMode(MODE_0,MODE_1);
  if(!mode){
    // Jumper present: start in Config mode
    enterConfigMode();
  }else{
    // Radio mode: try to connect, fall back to Config mode if the network is unavailable
    mConfig.stMode();
    unsigned long started = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - started < WIFI_CONNECT_TIMEOUT_MS){
      flashLED(LED_WIFI,150);delay(500);
    }
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("WiFi not available, entering config mode");
      enterConfigMode();
    } else {
      // Station connected: solid WiFi LED
      digitalWrite(LED_WIFI, HIGH);
      WiFi.onEvent(WiFiStationDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
      // Advertise the configured hostname on the LAN (mDNS)
      String hostName = mConfig.readHostFromFile();
      if (hostName.length()) MDNS.begin(hostName.c_str());
      // Web config, reachable on the device's LAN address
      mConfig.startServer();
      // Initalise Audio
      mRadio.init(I2S_DOUT, I2S_BCLK, I2S_LRC, I2S_GAIN, I2S_SD);
      // Get and Set Station URL
      String url = mConfig.readUrlFromFile();
      diagnoseStream(url);
      mRadio.setStation(url);
      Serial.printf("Free heap: %u bytes\n", ESP.getFreeHeap());
      Serial.printf("Volume: %d (raw %d)\n", getVolume(), analogRead(VOL));
    }
  }
}

void loop() {
  if(mode){
    /** 
     *  V1 Hardware only
     *  ----------------------
     *  As battery is on mechanical switch we treat minimum volume
     *  as effectly a "charge only" mode
     */
    if(getVolume() >1){
     mRadio.setVolume(getVolume());
     mRadio.play();
    }
    // Periodic heap report: the audio buffers and MP3 decoder are large
    // single allocations, so the largest free block matters as much as
    // the total free heap.
    static unsigned long lastMemPrint = 0;
    if (millis() - lastMemPrint > 10000) {
      lastMemPrint = millis();
      Serial.printf("Mem: free %u, largest %u\n", (unsigned)ESP.getFreeHeap(),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    }
    // If the WiFi link stays down, drop to the config access point
    if (WiFi.status() != WL_CONNECTED) {
      if (!noWifiSince) noWifiSince = millis();
      if (millis() - noWifiSince >= WIFI_FAILOVER_MS) {
        Serial.println("WiFi still down, entering config mode");
        enterConfigMode();
      }
    } else {
      noWifiSince = 0;
    }
  }
}

// Get volume state, mapped 1-20
int getVolume()
{
  return map(analogRead(VOL), 0, 4095, 1, 20);
}

// Check Battery Level
void CheckBattery( void * _VBATT) {
  float voltage = ((float)analogRead(*((int*)_VBATT)) / 4095) * 3.3 * 2 * 1.035;
  int timer = 200;
  for(;;) {
    if(timer >= 200){ voltage = ((float)analogRead(*((int*)_VBATT)) / 4095) * 3.3 * 2 * 1.035; timer = 0; }
      if(voltage > 4) {
        // Charging: solid battery LED
        digitalWrite(LED_BATT,HIGH);
      }else{
        if(voltage > 3.7){
          digitalWrite(LED_BATT,HIGH);    // Normal Range
          delay(1000);
        }else{
          if(voltage > 3.5){              // Lower End
            flashLED(LED_BATT,500);
          }else{                   
            flashLED(LED_BATT,150);       // Low
            if(voltage <= 3.1){
              flashLED(LED_BATT,50);      // Danger
              Serial.println("Battery low, going to sleep");
              delay(1000);
              Serial.flush(); 
              esp_deep_sleep_start();
            }
          }
        }
      }
    timer++;
    Serial.print("Battery:");
    Serial.println(voltage);
    Serial.print("RSSI:");
    Serial.println(WiFi.RSSI());
  }
}

// Flash an LED
void flashLED(int LED, int SPEED)
{
  digitalWrite(LED,HIGH);
  delay(SPEED);
  digitalWrite(LED, LOW);
  delay(SPEED);
}


void WiFiStationDisconnected(arduino_event_id_t event, arduino_event_info_t info){
  Serial.println("Disconnected from WiFi access point");
  Serial.print("WiFi lost connection. Reason: ");
  Serial.println(info.wifi_sta_disconnected.reason);
  Serial.println("Trying to Reconnect");
  WiFi.reconnect();
}
