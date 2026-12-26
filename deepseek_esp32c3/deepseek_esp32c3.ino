#include <Arduino.h>
#include <SPI.h>
#include <USB.h>
#include <USBCDC.h>
#include <USBHIDKeyboard.h>
#include <USBHIDMouse.h>

#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#define PIN_SCL 4
#define PIN_SDA 6
#define PIN_RES 5
#define PIN_DC 7
#define PIN_CS 10
#define PIN_BLK 3
#define PIN_BUTTON 9

USBCDC USBSerial;
USBHIDKeyboard Keyboard;
USBHIDMouse Mouse;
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

static uint8_t parseKey(const String &name) {
  String key = name;
  key.trim();
  key.toLowerCase();
  if (key == "ctrl" || key == "control") return KEY_LEFT_CTRL;
  if (key == "shift") return KEY_LEFT_SHIFT;
  if (key == "alt") return KEY_LEFT_ALT;
  if (key == "win" || key == "gui") return KEY_LEFT_GUI;
  if (key == "tab") return KEY_TAB;
  if (key == "enter" || key == "return") return KEY_RETURN;
  if (key == "esc" || key == "escape") return KEY_ESC;
  if (key == "space") return ' ';
  if (key == "backspace") return KEY_BACKSPACE;
  if (key == "delete") return KEY_DELETE;
  if (key == "up") return KEY_UP_ARROW;
  if (key == "down") return KEY_DOWN_ARROW;
  if (key == "left") return KEY_LEFT_ARROW;
  if (key == "right") return KEY_RIGHT_ARROW;
  if (key.length() == 1) return (uint8_t)toupper((unsigned char)key[0]);
  return 0;
}

static void sendHotkey(const String &hotkey) {
  uint8_t keys[8];
  int count = 0;

  int start = 0;
  for (int i = 0; i <= (int)hotkey.length(); i++) {
    if (i == (int)hotkey.length() || hotkey[i] == '+') {
      String name = hotkey.substring(start, i);
      uint8_t key = parseKey(name);
      if (key != 0 && count < 8) keys[count++] = key;
      start = i + 1;
    }
  }

  for (int i = 0; i < count; i++) Keyboard.press(keys[i]);
  delay(60);
  for (int i = count - 1; i >= 0; i--) Keyboard.release(keys[i]);
}

static void openApp(const String &app) {
  sendHotkey("win+r");
  delay(300);
  if (app == "记事本" || app == "notepad") Keyboard.print("notepad");
  else if (app == "计算器" || app == "calc") Keyboard.print("calc");
  else if (app == "资源管理器" || app == "explorer") Keyboard.print("explorer");
  else if (app == "chrome") Keyboard.print("chrome");
  else if (app == "edge") Keyboard.print("msedge");
  else if (app == "vscode" || app == "code") Keyboard.print("code");
  else if (app == "画图" || app == "mspaint") Keyboard.print("mspaint");
  else if (app == "cmd") Keyboard.print("cmd");
  else if (app == "powershell") Keyboard.print("powershell");
  else Keyboard.print(app);
  Keyboard.press(KEY_RETURN);
  delay(60);
  Keyboard.release(KEY_RETURN);
}

static bool parseRatio(const String &arg, int &x, int &y) {
  int comma = arg.indexOf(',');
  if (comma < 0) return false;
  float rx = arg.substring(0, comma).toFloat();
  float ry = arg.substring(comma + 1).toFloat();
  rx = constrain(rx, 0.0f, 1.0f);
  ry = constrain(ry, 0.0f, 1.0f);
  x = (int)(rx * 254.0f - 127.0f);
  y = (int)(ry * 254.0f - 127.0f);
  return true;
}

static void runAction(const String &action, const String &arg) {
  if (action == "open_app") {
    openApp(arg);
  } else if (action == "close_app") {
    sendHotkey("alt+f4");
  } else if (action == "type_text") {
    Keyboard.print(arg);
  } else if (action == "hotkey") {
    sendHotkey(arg);
  } else if (action == "lock_screen") {
    sendHotkey("win+l");
  } else if (action == "volume_up") {
    Keyboard.press(KEY_MEDIA_VOLUME_UP);
    delay(60);
    Keyboard.release(KEY_MEDIA_VOLUME_UP);
  } else if (action == "volume_down") {
    Keyboard.press(KEY_MEDIA_VOLUME_DOWN);
    delay(60);
    Keyboard.release(KEY_MEDIA_VOLUME_DOWN);
  } else if (action == "volume_mute") {
    Keyboard.press(KEY_MEDIA_MUTE);
    delay(60);
    Keyboard.release(KEY_MEDIA_MUTE);
  } else if (action == "media_play_pause") {
    Keyboard.press(KEY_MEDIA_PLAY_PAUSE);
    delay(60);
    Keyboard.release(KEY_MEDIA_PLAY_PAUSE);
  } else if (action == "media_next") {
    Keyboard.press(KEY_MEDIA_NEXT_TRACK);
    delay(60);
    Keyboard.release(KEY_MEDIA_NEXT_TRACK);
  } else if (action == "media_prev") {
    Keyboard.press(KEY_MEDIA_PREVIOUS_TRACK);
    delay(60);
    Keyboard.release(KEY_MEDIA_PREVIOUS_TRACK);
  } else if (action == "screenshot") {
    sendHotkey("win+shift+s");
  } else if (action == "mouse_move" ||
             action == "mouse_click" ||
             action == "mouse_rightclick" ||
             action == "mouse_dblclick") {
    int x, y;
    if (parseRatio(arg, x, y)) {
      if (action != "mouse_move") {
        // Direct movement from a normalized coordinate is only approximate
        // in HID mode because the ESP32 cannot read the Windows resolution.
        (void)x;
        (void)y;
      }
    }
  } else if (action == "mouse_scroll") {
    int wheel = arg == "down" ? -1 : 1;
    Mouse.move(0, 0, wheel);
  }
}

static void processLine(String line) {
  line.trim();
  if (line.length() == 0) return;

  if (line == "PING") {
    USBSerial.println("PONG");
    drawStatus("USB Connected", "Waiting for commands", "");
    return;
  }

  String action = jsonValue(line, "action");
  String arg = jsonValue(line, "arg");
  if (action.length() == 0) {
    USBSerial.println("{\"ok\":false,\"reply\":\"invalid action\"}");
    return;
  }

  runAction(action, arg);
  drawStatus("Executed", action, arg);
  USBSerial.print("{\"ok\":true,\"action\":\"");
  USBSerial.print(action);
  USBSerial.println("\"}");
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

  USB.begin();
  USBSerial.begin();
  Keyboard.begin();
  Mouse.begin();
  serialLine = "";

  Serial.println("USB HID PC Agent ready");
}

void loop() {
  while (USBSerial.available()) {
    char c = (char)USBSerial.read();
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
    sendHotkey("win+d");
  }
  lastPressed = pressed;

  delay(5);
}
