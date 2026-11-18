#include <Arduino.h>
#include "FS.h"
#include <SPIFFS.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include "mwr_config.h"

const char* PARAM_INPUT_1 = "host";
const char* PARAM_INPUT_2 = "ssid";
const char* PARAM_INPUT_3 = "pass";
const char* PARAM_INPUT_4 = "url";
const char* PARAM_INPUT_5 = "stations";

String host;
String ssid;
String pass;
String url;

const char* ssidPath = "/ssid.txt";
const char* passPath = "/pass.txt";
const char* hostPath = "/host.txt";
const char* urlPath = "/url.txt";
const char* stationsPath = "/stations.txt";

IPAddress localIP(192,168,4,1);
IPAddress localGateway(192,168,4,1);
IPAddress subnet(255,255,255,0);

AsyncWebServer server(80);

MWConfig::ApplyStationFn applyStationFn = nullptr;

// Return the n-th (1-based) non-empty line of list, or an empty String
String nthLine(const String &list, int n) {
  int found = 0;
  int start = 0;
  int len = list.length();
  for (int i = 0; i <= len; i++) {
    if (i == len || list[i] == '\n' || list[i] == '\r') {
      String line = list.substring(start, i);
      line.trim();
      if (line.length()) {
        found++;
        if (found == n) return line;
      }
      start = i + 1;
    }
  }
  return String();
}

MWConfig::MWConfig()
{}

void MWConfig::setApplyStationFn(ApplyStationFn fn)
{
  applyStationFn = fn;
}

int MWConfig::detectMode(int source, int sink)
{
  pinMode(source,OUTPUT);
  pinMode(sink,INPUT_PULLUP);
  delay(1);
  digitalWrite(source,LOW);
  delay(1);
  int mode = digitalRead(sink);
  Serial.println(mode);
  delay(1);
  digitalWrite(source,LOW);
  if(!mode){ Serial.println("Configuration Jumper Detected"); }
  return mode;
}

// Register the web config routes and start serving.
// Called from apMode() (config access point) and from radio mode
// (reachable on the device's LAN address).
void MWConfig::startServer()
{
    // Web Server Root URL (prefilled with the current on-disk settings)
    server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
      Serial.println("Inbound Request");
      File file = SPIFFS.open("/index.html");
      String html = file ? file.readString() : String();
      file.close();
      String curHost = MWConfig::readFile(SPIFFS, hostPath);
      String curSsid = MWConfig::readFile(SPIFFS, ssidPath);
      String curUrl = MWConfig::readFile(SPIFFS, urlPath);
      String curStations = MWConfig::readFile(SPIFFS, stationsPath);
      if (!curStations.length()) curStations = curUrl;
      String buttons = "";
      int n = 1;
      while (true) {
        String line = nthLine(curStations, n);
        if (!line.length()) break;
        buttons += "<button type=\"button\" onclick=\"switchStation(" + String(n) + ")\">" + String(n) + ". " + line + "</button> ";
        n++;
      }
      if (!buttons.length()) buttons = "(no streams saved yet)";
      html.replace("{{HOST}}", curHost);
      html.replace("{{SSID}}", curSsid);
      html.replace("{{STATIONS}}", curStations);
      html.replace("{{STATION_BUTTONS}}", buttons);
      html.replace("{{URL}}", curUrl);
      request->send(200, "text/html", html);
    });

    // Switch the active stream to the n-th saved one (hot swap if the radio is playing)
    server.on("/station", HTTP_GET, [](AsyncWebServerRequest *request){
      int i = 0;
      if (request->hasParam("i")) i = request->getParam("i")->value().toInt();
      String line = nthLine(MWConfig::readFile(SPIFFS, stationsPath), i);
      if (line.length()) {
        MWConfig::writeFile(SPIFFS, urlPath, line.c_str());
        Serial.println("Active stream: " + line);
        request->send(200, "text/plain", "Now playing: " + line);
        if (applyStationFn) applyStationFn(line);
      } else {
        request->send(400, "text/plain", "Unknown stream " + String(i));
      }
    });

    server.serveStatic("/", SPIFFS, "/");

    server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) {
      int params = request->params();
      for(int i=0;i<params;i++){
        const AsyncWebParameter* p = request->getParam(i);
        if(p->isPost()){
          if (p->name() == PARAM_INPUT_1) {
            host = p->value().c_str();
            writeFile(SPIFFS, hostPath, host.c_str());
          }
          // HTTP POST ssid value
          if (p->name() == PARAM_INPUT_2) {
            ssid = p->value().c_str();
            // Write file to save value
            writeFile(SPIFFS, ssidPath, ssid.c_str());
          }
          // HTTP POST pass value (leave blank to keep the current password)
          if (p->name() == PARAM_INPUT_3) {
            if (p->value().length()) {
              pass = p->value().c_str();
              // Write file to save value
              writeFile(SPIFFS, passPath, pass.c_str());
            } else {
              Serial.println("No password supplied, keeping current one");
            }
          }
          // HTTP POST url value (active stream)
          if (p->name() == PARAM_INPUT_4) {
            url = p->value().c_str();
            writeFile(SPIFFS, urlPath, url.c_str());
          }
          // HTTP POST stations value (saved streams, one per line)
          if (p->name() == PARAM_INPUT_5) {
            String list = p->value();
            list.trim();
            String out = "";
            int start = 0;
            int len = list.length();
            for (int j = 0; j <= len; j++) {
              if (j == len || list[j] == '\n' || list[j] == '\r') {
                String line = list.substring(start, j);
                line.trim();
                if (line.length()) out += line + "\n";
                start = j + 1;
              }
            }
            if (out.length()) {
              writeFile(SPIFFS, stationsPath, out.c_str());
              Serial.println("Station list saved");
            }
          }
        }
      }
      request->send(200, "text/plain", "Done. "+host+" will restart");
      delay(3000);
      ESP.restart();
    });

    server.begin();
}

void MWConfig::apMode()
{
  // Load current settings for the WiFi connection
  host = readFile(SPIFFS, hostPath);
  ssid = readFile(SPIFFS, ssidPath);
  pass = readFile(SPIFFS, passPath);

  Serial.println("Starting WiFi in AP Mode");
  WiFi.disconnect();
  WiFi.softAPConfig(localIP,localGateway,subnet);
  WiFi.softAP("MWR-WIFI-SETUP", NULL);

  startServer();
}

void MWConfig::stMode()
{
  Serial.println("Starting WiFi in Station Mode");
  host = readFile(SPIFFS, hostPath);
  ssid = readFile(SPIFFS, ssidPath);
  pass = readFile(SPIFFS, passPath);
  WiFi.disconnect();
  // The hostname must be set BEFORE the STA interface is enabled,
  // otherwise the default "esp32-<mac>" name is kept
  if (host.length()) WiFi.setHostname(host.c_str());
  WiFi.mode(WIFI_STA);
    Serial.print("Connecting to: ");
  Serial.println(ssid);
  if(pass.isEmpty()){
    Serial.println("with no password");
    WiFi.begin(ssid.c_str());
  }else{
    WiFi.begin(ssid.c_str(), pass.c_str());
  }
}

String MWConfig::readUrlFromFile()
{
  return readFile(SPIFFS, urlPath);
}

String MWConfig::readHostFromFile()
{
  return readFile(SPIFFS, hostPath);
}

// Read File from SPIFFS
String MWConfig::readFile(fs::FS &fs, const char * path){
  Serial.printf("Reading file: %s\r\n", path);

  File file = fs.open(path);
  if(!file || file.isDirectory()){
    Serial.println("- failed to open file for reading");
    return String();
  }
  String fileContent;
  while(file.available()){
    fileContent = file.readStringUntil('\n');
    break;
  }
  return fileContent;
}

// Write file to SPIFFS
void MWConfig::writeFile(fs::FS &fs, const char * path, const char * message){
  Serial.printf("Writing file: %s\r\n", path);

  File file = fs.open(path, FILE_WRITE);
  if(!file){
    Serial.println("- failed to open file for writing");
    return;
  }
  if(file.print(message)){
    Serial.println("- file written");
  } else {
    Serial.println("- frite failed");
  }
}
