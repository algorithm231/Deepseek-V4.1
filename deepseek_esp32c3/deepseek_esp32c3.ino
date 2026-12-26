#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#define PIN_SCL 4
#define PIN_SDA 6
#define PIN_RES 5
#define PIN_DC 7
#define PIN_CS 10
#define PIN_BLK 3
#define PIN_BUTTON 9

Adafruit_ST7789 display(PIN_CS, PIN_DC, PIN_RES);
String serialLine;

static void drawStatus(const String &line1,
                       const String &line2 = "",
                       const String &line3 = "") {
  display.fillScreen(ST77XX_BLACK);
  display.setTextColor(ST77XX_CYAN);
  display.setTextSize(2);
  display.setCursor(8, 8);
  display.println("USB PC Agent");
  display.drawLine(8, 36, 232, 36, ST77XX_CYAN);
  display.setTextColor(ST77XX_WHITE);
  display.setTextSize(2);
  display.setCursor(8, 52);
  display.println(line1);
  display.setCursor(8, 92);
  display.println(line2);
  display.setCursor(8, 132);
  display.println(line3);
}

static String jsonValue(const String &json, const String &key) {
  String pattern = "\"" + key + "\"";
  int keyPos = json.indexOf(pattern);
  if (keyPos < 0) return "";

  int colonPos = json.indexOf(':', keyPos + pattern.length());
  if (colonPos < 0) return "";

  int start = colonPos + 1;
  while (start < (int)json.length() &&
         (json[start] == ' ' || json[start] == '\t')) {
    start++;
  }
  if (start >= (int)json.length() || json[start] != '"') return "";

  start++;
  String value;
  bool escaped = false;
  for (int i = start; i < (int)json.length(); i++) {
    char c = json[i];
    if (escaped) {
      if (c == 'n') value += '\n';
      else if (c == 'r') value += '\r';
      else if (c == 't') value += '\t';
      else value += c;
      escaped = false;
    } else if (c == '\\') {
      escaped = true;
    } else if (c == '"') {
      break;
    } else {
      value += c;
    }
  }
  return value;
}

static void processLine(String line) {
  line.trim();
  if (line.length() == 0) return;

  if (line == "PING") {
    Serial.println("PONG");
    drawStatus("USB Connected", "Waiting for commands", "");
    return;
  }

  String action = jsonValue(line, "action");
  String arg = jsonValue(line, "arg");
  if (action.length() == 0) {
    Serial.println("{\"ok\":false,\"reply\":\"invalid action\"}");
    return;
  }

  drawStatus("Command", action, arg);
  Serial.print("{\"ok\":true,\"action\":\"");
  Serial.print(action);
  Serial.println("\"}");
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_BLK, OUTPUT);
  digitalWrite(PIN_BLK, HIGH);
  pinMode(PIN_BUTTON, INPUT_PULLUP);

  SPI.begin(PIN_SCL, -1, PIN_SDA, PIN_CS);
  display.init(240, 240);
  display.setRotation(0);
  drawStatus("USB Mode", "Connect via USB", "No Wi-Fi AP");

  serialLine = "";
  Serial.println("USB PC Agent ready");
  Serial.println("PING");
}

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      processLine(serialLine);
      serialLine = "";
    } else if (serialLine.length() < 2048) {
      serialLine += c;
    }
  }

  static bool lastPressed = false;
  bool pressed = digitalRead(PIN_BUTTON) == LOW;
  if (pressed && !lastPressed) {
    Serial.println("{\"action\":\"hotkey\",\"arg\":\"win+d\",\"reply\":\"显示桌面\"}");
  }
  lastPressed = pressed;

  delay(5);
}
