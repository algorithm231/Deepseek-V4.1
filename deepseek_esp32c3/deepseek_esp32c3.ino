#include <Arduino.h>
#include <Preferences.h>
#include <SPI.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <WebServer.h>

#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#define PIN_SCL 4
#define PIN_SDA 6
#define PIN_RES 5
#define PIN_DC 7
#define PIN_CS 10
#define PIN_BLK 3
#define PIN_BUTTON 9

static const char *AP_SSID = "ESP32-C3-PC-Agent";
static const char *AP_PASSWORD = "12345678";
static const uint16_t PC_UDP_PORT = 9999;
static const uint16_t ESP_UDP_PORT = 9998;

Preferences preferences;
WebServer server(80);
WiFiUDP udp;
Adafruit_ST7789 display(PIN_CS, PIN_DC, PIN_RES);

String wifiSsid;
String wifiPassword;
String pcIp;

static String jsonEscape(const String &value) {
  String out;
  out.reserve(value.length() + 16);
  for (size_t i = 0; i < value.length(); i++) {
    char c = value.charAt(i);
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else out += c;
  }
  return out;
}

static String htmlEscape(const String &value) {
  String out = value;
  out.replace("&", "&amp;");
  out.replace("\"", "&quot;");
  out.replace("<", "&lt;");
  out.replace(">", "&gt;");
  return out;
}

static void loadConfig() {
  preferences.begin("pc-agent", false);
  wifiSsid = preferences.getString("ssid", "");
  wifiPassword = preferences.getString("password", "");
  pcIp = preferences.getString("pc_ip", "");
  preferences.end();
}

static void saveConfig(const String &ssid, const String &password, const String &ip) {
  preferences.begin("pc-agent", false);
  preferences.putString("ssid", ssid);
  preferences.putString("password", password);
  preferences.putString("pc_ip", ip);
  preferences.end();

  wifiSsid = ssid;
  wifiPassword = password;
  pcIp = ip;
}

static void drawStatus(const String &line1,
                       const String &line2 = "",
                       const String &line3 = "") {
  display.fillScreen(ST77XX_BLACK);
  display.setTextColor(ST77XX_CYAN);
  display.setTextSize(2);
  display.setCursor(8, 8);
  display.println("PC Control");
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

static bool sendToPc(const String &command, String &reply) {
  if (pcIp.length() == 0) {
    reply = "PC IP 未配置";
    return false;
  }

  IPAddress ip;
  if (!ip.fromString(pcIp)) {
    reply = "PC IP 格式错误";
    return false;
  }

  udp.beginPacket(ip, PC_UDP_PORT);
  udp.print(command);
  udp.endPacket();
  reply = "已发送: " + command;
  drawStatus("Sent", pcIp, command);
  return true;
}

static void handleRoot() {
  String html = R"rawliteral(
<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32-C3 PC 控制器</title>
<style>
body{font-family:system-ui;background:#111;color:#eee;margin:0;padding:20px}
.card{max-width:520px;margin:auto;background:#1b1b1b;padding:18px;border-radius:12px}
input,button{box-sizing:border-box;width:100%;padding:11px;margin:6px 0;font-size:16px}
input{background:#2b2b2b;color:#fff;border:1px solid #444;border-radius:6px}
button{background:#087;color:#fff;border:0;border-radius:6px;cursor:pointer}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.small{font-size:13px;color:#aaa}
</style>
</head>
<body>
<div class="card">
<h2>ESP32-C3 PC 控制器</h2>
<p class="small" id="status"></p>
<form id="config">
<input name="ssid" placeholder="Wi-Fi 名称" value=")rawliteral";
  html += htmlEscape(wifiSsid);
  html += R"rawliteral(" required>
<input name="password" type="password" placeholder="Wi-Fi 密码" value=")rawliteral";
  html += htmlEscape(wifiPassword);
  html += R"rawliteral(">
<input name="pc_ip" placeholder="PC 局域网 IP，例如 192.168.1.100" value=")rawliteral";
  html += htmlEscape(pcIp);
  html += R"rawliteral(" required>
<button type="submit">保存并连接</button>
</form>
<div class="grid">
<button onclick="send('C')">打开控制台</button>
<button onclick="send('lock_screen')">锁屏</button>
<button onclick="send('open_app:notepad')">记事本</button>
<button onclick="send('open_app:mspaint')">画图</button>
<button onclick="send('hotkey:win+d')">显示桌面</button>
<button onclick="send('hotkey:alt+tab')">切换窗口</button>
</div>
</div>
<script>
function setStatus(s){document.getElementById('status').textContent=s}
async function send(c){
  const r=await fetch('/send?cmd='+encodeURIComponent(c));
  const j=await r.json();
  setStatus(j.reply);
}
document.getElementById('config').onsubmit=async e=>{
  e.preventDefault();
  const d=new FormData(e.target);
  const r=await fetch('/config',{method:'POST',body:new URLSearchParams(d)});
  const j=await r.json();
  setStatus(j.reply);
};
</script>
</body>
</html>)rawliteral";

  server.send(200, "text/html; charset=utf-8", html);
}

static void handleConfig() {
  if (!server.hasArg("ssid") || !server.hasArg("pc_ip")) {
    server.send(400, "application/json",
                "{\"ok\":false,\"reply\":\"缺少参数\"}");
    return;
  }

  String ssid = server.arg("ssid");
  String password = server.hasArg("password") ? server.arg("password") : "";
  String ip = server.arg("pc_ip");
  saveConfig(ssid, password, ip);

  server.send(200, "application/json",
              "{\"ok\":true,\"reply\":\"已保存，正在连接 Wi-Fi...\"}");
  delay(300);
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), password.c_str());
  drawStatus("Saved", ip, "Connecting...");
}

static void handleSend() {
  if (!server.hasArg("cmd")) {
    server.send(400, "application/json",
                "{\"ok\":false,\"reply\":\"缺少命令\"}");
    return;
  }

  String reply;
  bool ok = sendToPc(server.arg("cmd"), reply);
  String body = "{\"ok\":";
  body += ok ? "true" : "false";
  body += ",\"reply\":\"";
  body += jsonEscape(reply);
  body += "\"}";
  server.send(ok ? 200 : 400, "application/json", body);
}

static void receiveResponse() {
  int size = udp.parsePacket();
  if (size <= 0) return;

  char buf[256];
  int count = udp.read(buf, sizeof(buf) - 1);
  if (count > 0) {
    buf[count] = 0;
    drawStatus("PC reply", buf, "");
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_BLK, OUTPUT);
  digitalWrite(PIN_BLK, HIGH);
  pinMode(PIN_BUTTON, INPUT_PULLUP);

  SPI.begin(PIN_SCL, -1, PIN_SDA, PIN_CS);
  display.init(240, 240);
  display.setRotation(0);
  drawStatus("Starting...", "Loading config", "");

  loadConfig();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASSWORD);

  if (wifiSsid.length() > 0) {
    WiFi.begin(wifiSsid.c_str(), wifiPassword.c_str());
  }

  udp.begin(ESP_UDP_PORT);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/config", HTTP_POST, handleConfig);
  server.on("/send", HTTP_GET, handleSend);
  server.begin();

  drawStatus("AP Ready", "ESP32-C3-PC-Agent", "Open 192.168.4.1");
  Serial.printf("AP: %s\n", AP_SSID);
  Serial.printf("Config: http://%s\n", WiFi.softAPIP().toString().c_str());
}

void loop() {
  server.handleClient();
  receiveResponse();

  static bool lastPressed = false;
  bool pressed = digitalRead(PIN_BUTTON) == LOW;
  if (pressed && !lastPressed) {
    String reply;
    sendToPc("C", reply);
  }
  lastPressed = pressed;

  delay(10);
}
