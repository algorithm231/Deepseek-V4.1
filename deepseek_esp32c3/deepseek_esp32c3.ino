// ESP32-C3 DeepSeek —— 手机网页输入 + SPI TFT 彩屏显示回复
// 依赖：ArduinoJson、Adafruit GFX Library、Adafruit ST7735 and ST7789 Library、U8g2_for_Adafruit_GFX
// 目标板：esp32:esp32:esp32c3

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <Adafruit_ST7735.h>
#include <U8g2_for_Adafruit_GFX.h>

// ==================== 1. 硬件引脚配置 ====================
#define PIN_SCL 4
#define PIN_SDA 6
#define PIN_RES 5
#define PIN_DC  7
#define PIN_CS  10
#define PIN_BLK 3

// 屏幕驱动/分辨率：按你实际买的屏修改
#define USE_ST7789          // 若是 ST7735 屏，注释掉这行
#define TFT_WIDTH  240      // ST7789 常见 240x240 / 240x320；ST7735 常见 128x160 / 128x128
#define TFT_HEIGHT 240
#define TFT_ROTATION 2      // 方向 0~3
// ========================================================

// ==================== 2. 用户配置 =======================
const char* WIFI_SSID = "602";
const char* WIFI_PASS = "13870961620";
const char* API_KEY   = "sk-79da3af6305b49aaacf1fdc3bd24632a";

const char* API_HOST  = "api.deepseek.com";
const char* API_PATH  = "/chat/completions";
const char* MODEL     = "deepseek-flash";
const int   MAX_TOKENS = 1024;
const char* MDNS_NAME = "esp32c3";
// ========================================================

static const size_t MAX_LINE_LEN   = 2048;
static const size_t MAX_INPUT_LEN  = 800;
static const uint32_t LINE_TIMEOUT = 30000;
static const size_t DISP_BUF_MAX   = 1200;   // 屏幕只保留最近一段文本

// 补全 Adafruit 库中缺失的颜色宏定义
#ifndef ST77XX_DARKGREY
  #define ST77XX_DARKGREY 0x7BEF
#endif

WebServer server(80);
WiFiClientSecure tls;

#ifdef USE_ST7789
Adafruit_ST7789 tft = Adafruit_ST7789(PIN_CS, PIN_DC, PIN_RES);
#else
Adafruit_ST7735 tft = Adafruit_ST7735(PIN_CS, PIN_DC, PIN_RES);
#endif
U8G2_FOR_ADAFRUIT_GFX u8g2fonts;

String dispBuf;
String dispStatus = "Booting...";
unsigned long lastDrawMs = 0;

// ---------- 屏幕初始化 ----------
static void initDisplay() {
    // 背光控制
    pinMode(PIN_BLK, OUTPUT);
    digitalWrite(PIN_BLK, HIGH);   // 若背光低电平点亮，改成 LOW

    // 自定义硬件 SPI 引脚：SCK=4, MISO=-1, MOSI=6, CS=10
    SPI.begin(PIN_SCL, -1, PIN_SDA, PIN_CS);

#ifdef USE_ST7789
    tft.init(TFT_WIDTH, TFT_HEIGHT);
#else
    tft.initR(INITR_BLACKTAB);     // ST7735 按实际屏改 INITR_GREENTAB / INITR_REDTAB 等
#endif
    tft.setRotation(TFT_ROTATION);
    tft.fillScreen(ST77XX_BLACK);

    u8g2fonts.begin(tft);
    u8g2fonts.setFontMode(1);
    u8g2fonts.setFontDirection(0);
    u8g2fonts.setForegroundColor(ST77XX_WHITE);
    u8g2fonts.setBackgroundColor(ST77XX_BLACK);
    u8g2fonts.setFont(u8g2_font_wqy12_t_chinese1);  // 12px 中文
}

// ---------- 绘制屏幕：状态栏 + 正文 ----------
static void drawScreen() {
    tft.fillScreen(ST77XX_BLACK);

    u8g2fonts.setForegroundColor(ST77XX_CYAN);
    u8g2fonts.drawUTF8(2, 12, dispStatus.c_str());
    tft.drawFastHLine(0, 15, TFT_WIDTH, ST77XX_DARKGREY);

    u8g2fonts.setForegroundColor(ST77XX_WHITE);

    const int marginX = 2;
    const int maxW    = TFT_WIDTH - 4;
    const int lineH   = 14;
    const int topY    = 15 + lineH;

    const int maxLines = (TFT_HEIGHT - topY) / lineH;
    String lines[24];   // 限制栈上数组大小，防止 C3 栈溢出
    int lineCount = 0;
    String curLine;
    int curW = 0;

    size_t i = 0;
    while (i < dispBuf.length() && lineCount < 24) {
        unsigned char c = (unsigned char)dispBuf[i];
        size_t charLen = 1;
        if      ((c & 0x80) == 0)    charLen = 1;
        else if ((c & 0xE0) == 0xC0) charLen = 2;
        else if ((c & 0xF0) == 0xE0) charLen = 3;
        else if ((c & 0xF8) == 0xF0) charLen = 4;
        if (i + charLen > dispBuf.length()) break;

        String ch = dispBuf.substring(i, i + charLen);
        i += charLen;

        if (ch == "\n") {
            lines[lineCount++] = curLine;
            curLine = ""; curW = 0;
            continue;
        }
        int w = u8g2fonts.getUTF8Width(ch.c_str());
        if (curW + w > maxW && curLine.length() > 0) {
            lines[lineCount++] = curLine;
            curLine = ch; curW = w;
        } else {
            curLine += ch; curW += w;
        }
    }
    if (curLine.length() > 0 && lineCount < 24) lines[lineCount++] = curLine;

    int showFrom = (lineCount > maxLines) ? (lineCount - maxLines) : 0;
    for (int k = showFrom; k < lineCount; k++) {
        int y = topY + (k - showFrom) * lineH;
        u8g2fonts.drawUTF8(marginX, y, lines[k].c_str());
    }
}

static void appendDisplay(const String& text) {
    dispBuf += text;
    if (dispBuf.length() > DISP_BUF_MAX)
        dispBuf = dispBuf.substring(dispBuf.length() - DISP_BUF_MAX);
}

static void setStatus(const String& s) {
    dispStatus = s;
    drawScreen();
}

static void maybeDraw() {
    unsigned long now = millis();
    if (now - lastDrawMs >= 150) {
        lastDrawMs = now;
        drawScreen();
    }
}

// ---------- 网页（PROGMEM，不占 RAM） ----------
const char INDEX_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32-C3 DeepSeek</title>
<style>
*{box-sizing:border-box}
body{font-family:system-ui,sans-serif;margin:0;padding:14px;background:#111;color:#eee}
h3{margin:6px 0 10px}
textarea{width:100%;height:90px;background:#1c1c1c;color:#eee;border:1px solid #444;padding:10px;border-radius:6px;font-size:16px}
button{padding:10px 22px;margin-top:8px;background:#27a;color:#fff;border:0;border-radius:6px;font-size:16px}
button:active{background:#158}
#out{white-space:pre-wrap;margin-top:14px;padding:10px;background:#000;border:1px solid #333;border-radius:6px;min-height:120px;font-size:15px;line-height:1.5}
</style></head><body>
<h3>DeepSeek (ESP32-C3)</h3>
<textarea id="q" placeholder="输入问题..."></textarea><br>
<button onclick="ask()">发送</button>
<div id="out"></div>
<script>
async function ask(){
  const q=document.getElementById('q').value.trim();
  if(!q)return;
  const out=document.getElementById('out');
  out.textContent='思考中...';
  try{
    const r=await fetch('/ask?q='+encodeURIComponent(q));
    if(!r.ok){out.textContent='HTTP '+r.status;return;}
    out.textContent='';
    const reader=r.body.getReader();
    const dec=new TextDecoder();
    while(true){
      const {done,value}=await reader.read();
      if(done)break;
      out.textContent+=dec.decode(value,{stream:true});
    }
  }catch(e){out.textContent='ERR: '+e;}
}
</script></body></html>)HTML";

// ---------- 逐行读取 ----------
static String readLine(WiFiClientSecure& c, size_t maxLen, uint32_t timeoutMs) {
    String line; line.reserve(128);
    uint32_t t0 = millis();
    while (millis() - t0 < timeoutMs) {
        bool got = false;
        while (c.available()) {
            int ch = c.read();
            if (ch < 0) break;
            got = true;
            if (ch == '\n') return line;
            if (ch != '\r' && line.length() < maxLen) line += (char)ch;
        }
        if (!got && !c.connected() && !c.available()) break;
        delay(1);
    }
    return line;
}

// ---------- 路由 ----------
static void handleRoot() {
    server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

static void handleAsk() {
    String q = server.arg("q");
    if (q.length() == 0) { server.send(400, "text/plain", "empty"); return; }
    if (q.length() > MAX_INPUT_LEN) q = q.substring(0, MAX_INPUT_LEN);

    dispBuf = "";
    setStatus("思考中...");

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Cache-Control", "no-cache");
    server.send(200, "text/plain; charset=utf-8", "");

    if (!tls.connect(API_HOST, 443)) {
        server.sendContent("[ERR] N API");
        server.sendContent("");
        setStatus("ERROR");
        return;
    }

    String body;
    {
        JsonDocument doc;
        doc["model"]      = MODEL;
        doc["stream"]     = true;
        doc["max_tokens"] = MAX_TOKENS;
        JsonArray msgs = doc["messages"].to<JsonArray>();
        JsonObject m   = msgs.add<JsonObject>();
        m["role"]    = "user";
        m["content"] = q;
        serializeJson(doc, body);
    }

    tls.print("POST "); tls.print(API_PATH); tls.print(" HTTP/1.1\r\n");
    tls.print("Host: "); tls.print(API_HOST); tls.print("\r\n");
    tls.print("Authorization: Bearer "); tls.print(API_KEY); tls.print("\r\n");
    tls.print("Content-Type: application/json\r\n");
    tls.print("Accept: text/event-stream\r\n");
    tls.print("Content-Length: "); tls.print(body.length()); tls.print("\r\n");
    tls.print("Connection: close\r\n\r\n");
    tls.print(body);

    // 跳过响应头
    while (true) {
        String line = readLine(tls, 512, 30000);
        if (line.length() == 0) break;
        if (!tls.connected() && !tls.available()) break;
    }

    // 读取 SSE 流
    while (tls.connected() || tls.available()) {
        String line = readLine(tls, MAX_LINE_LEN, LINE_TIMEOUT);
        if (line.length() == 0) {
            if (!tls.connected() && !tls.available()) break;
            continue;
        }
        if (!line.startsWith("data: ")) continue;

        String payload = line.substring(6);
        if (payload == "[DONE]") break;

        JsonDocument filter;
        filter["choices"][0]["delta"]["content"] = true;
        JsonDocument doc;
        if (!deserializeJson(doc, payload, DeserializationOption::Filter(filter))) {
            const char* piece = doc["choices"][0]["delta"]["content"] | "";
            if (piece && piece[0]) {
                server.sendContent(piece);
                appendDisplay(piece);
                maybeDraw();
            }
        }
    }

    tls.stop();
    server.sendContent("");
    setStatus("完成");
    drawScreen();
}

// ---------- setup / loop ----------
void setup() {
    Serial.begin(115200);
    delay(1000);

    initDisplay();
    setStatus("WiFi...");

    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
        delay(400);
        Serial.print('.');
    }
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("\n[ERR] WiFi 超时");
        setStatus("WiFi 超时");
        ESP.restart();
    }
    Serial.println();
    Serial.print("[WiFi] IP: ");
    Serial.println(WiFi.localIP());

    setStatus("IP " + WiFi.localIP().toString());

    if (MDNS.begin(MDNS_NAME)) {
        Serial.print("[mDNS] http://");
        Serial.print(MDNS_NAME);
        Serial.println(".local/");
    }

    tls.setInsecure();
    tls.setTimeout(60);

    server.on("/",    HTTP_GET, handleRoot);
    server.on("/ask", HTTP_GET, handleAsk);
    server.begin();

    Serial.println("[READY] 手机浏览器打开上面的地址");
}

void loop() {
    server.handleClient();
    delay(2);
}
