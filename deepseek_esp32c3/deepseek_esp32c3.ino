#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#pragma execution_character_set("utf-8")
#pragma comment(linker, "/SUBSYSTEM:CONSOLE")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ws2_32.lib")

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <gdiplus.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include <map>

using namespace Gdiplus;

// ===== 配置：DeepSeek =====
const std::wstring API_HOST = L"api.deepseek.com";
const std::wstring API_PATH = L"/v1/chat/completions";
const std::string  API_KEY  = "sk-79da3af6305b49aaacf1fdc3bd24632a";   // ★ https://platform.deepseek.com
const std::string  MODEL    = "deepseek-chat";

const int HTTP_PORT = 8080;
const int UDP_PORT  = 9999;

// ===== 白名单 =====
std::map<std::string, bool> ALLOWED = {
    {"open_app",          true},
    {"close_app",         true},
    {"type_text",         true},
    {"hotkey",            true},
    {"lock_screen",       true},
    {"volume",            true},
    {"media",             true},
    {"screenshot",        true},
    {"mouse_move",        true},
    {"mouse_click",       true},
    {"mouse_rightclick",  true},
    {"mouse_dblclick",    true},
    {"mouse_scroll",      true},
    {"mouse_click_dryrun", true},
    {"shutdown",          false},
    {"restart",           false},
};

std::map<std::string, std::string> APP_MAP = {
    {"notepad",    "notepad"},
    {"记事本",      "notepad"},
    {"calc",       "calc"},
    {"计算器",      "calc"},
    {"explorer",   "explorer"},
    {"资源管理器",   "explorer"},
    {"chrome",     "chrome"},
    {"edge",       "msedge"},
    {"vscode",     "code"},
    {"code",       "code"},
    {"cmd",        "cmd"},
    {"powershell", "powershell"},
    {"mspaint",    "mspaint"},
    {"画图",        "mspaint"},
};

// ===== 工具 =====
static std::wstring s2ws(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, NULL, 0);
    if (n <= 0) return L"";
    std::wstring w(n - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

static std::string url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = isdigit((unsigned char)s[i+1]) ? s[i+1]-'0' : toupper((unsigned char)s[i+1])-'A'+10;
            int lo = isdigit((unsigned char)s[i+2]) ? s[i+2]-'0' : toupper((unsigned char)s[i+2])-'A'+10;
            out += (char)((hi << 4) | lo);
            i += 2;
        } else if (s[i] == '+') {
            out += ' ';
        } else {
            out += s[i];
        }
    }
    return out;
}

static std::string base64_encode(const unsigned char* data, size_t len) {
    static const char B64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        int b0 = data[i];
        int b1 = (i + 1 < len) ? data[i + 1] : 0;
        int b2 = (i + 2 < len) ? data[i + 2] : 0;
        out += B64[b0 >> 2];
        out += B64[((b0 & 0x03) << 4) | (b1 >> 4)];
        out += (i + 1 < len) ? B64[((b1 & 0x0F) << 2) | (b2 >> 6)] : '=';
        out += (i + 2 < len) ? B64[b2 & 0x3F] : '=';
    }
    return out;
}

static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:   out += c;      break;
        }
    }
    return out;
}

static std::string json_get_string(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    size_t p = s.find(pat);
    if (p == std::string::npos) return "";
    p = s.find(':', p + pat.length());
    if (p == std::string::npos) return "";
    p++;
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t' ||
                            s[p] == '\n' || s[p] == '\r')) p++;
    if (p >= s.size() || s[p] != '"') return "";
    p++;
    std::string out;
    while (p < s.size()) {
        char c = s[p];
        if (c == '\\' && p + 1 < s.size()) {
            char n = s[p + 1];
            if (n == 'n') out += '\n';
            else if (n == 't') out += '\t';
            else if (n == 'r') out += '\r';
            else if (n == '"') out += '"';
            else if (n == '\\') out += '\\';
            else if (n == 'u' && p + 5 < s.size()) {
                unsigned int code = 0;
                sscanf(s.c_str() + p + 2, "%4x", &code);
                if (code < 0x80) out += (char)code;
                else if (code < 0x800) {
                    out += (char)(0xC0 | (code >> 6));
                    out += (char)(0x80 | (code & 0x3F));
                } else {
                    out += (char)(0xE0 | (code >> 12));
                    out += (char)(0x80 | ((code >> 6) & 0x3F));
                    out += (char)(0x80 | (code & 0x3F));
                }
                p += 6;
                continue;
            }
            else out += n;
            p += 2;
        }
        else if (c == '"') break;
        else { out += c; p++; }
    }
    return out;
}

// ===== GDI+ 编码器 =====
static int get_encoder_clsid(const WCHAR* fmt, CLSID* clsid) {
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    ImageCodecInfo* info = (ImageCodecInfo*)malloc(size);
    GetImageEncoders(num, size, info);
    int found = -1;
    for (UINT i = 0; i < num; i++) {
        if (wcscmp(info[i].MimeType, fmt) == 0) {
            *clsid = info[i].Clsid;
            found = i; break;
        }
    }
    free(info);
    return found;
}

// ===== WinHTTP POST =====
static std::string https_post(const std::wstring& host, const std::wstring& path,
                              const std::string& body, const std::string& bearer) {
    std::string result;
    HINTERNET hS = WinHttpOpen(L"Agent/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        NULL, NULL, 0);
    if (!hS) return result;
    WinHttpSetTimeouts(hS, 30000, 30000, 60000, 60000);

    HINTERNET hC = WinHttpConnect(hS, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hC) { WinHttpCloseHandle(hS); return result; }

    HINTERNET hR = WinHttpOpenRequest(hC, L"POST", path.c_str(),
        NULL, NULL, NULL, WINHTTP_FLAG_SECURE);
    if (!hR) { WinHttpCloseHandle(hC); WinHttpCloseHandle(hS); return result; }

    std::wstring wh = L"Content-Type: application/json\r\n";
    wh += L"Authorization: Bearer "; wh += s2ws(bearer); wh += L"\r\n";

    if (!WinHttpSendRequest(hR, wh.c_str(), -1,
                            (LPVOID)body.c_str(), (DWORD)body.size(),
                            (DWORD)body.size(), 0) ||
        !WinHttpReceiveResponse(hR, NULL)) {
        WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
        return result;
    }
    DWORD size = 0;
    char buf[4096];
    while (WinHttpQueryDataAvailable(hR, &size) && size > 0) {
        DWORD toRead = size > sizeof(buf) ? sizeof(buf) : size;
        DWORD read = 0;
        WinHttpReadData(hR, buf, toRead, &read);
        result.append(buf, read);
    }
    WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
    return result;
}

// ===== LLM 规划（DeepSeek：只能看文字，不能看图）=====
static const char* SYS_PROMPT =
    "你是一个 PC 控制助手。你看不到屏幕，只能根据用户文字描述推断。"
    "用户会用自然语言给出一个电脑操作需求，请只返回一行 JSON，格式："
    "{\"action\":\"...\", \"arg\":\"...\", \"reply\":\"给用户的简短回复\"}。"
    "可用 action：\n"
    "open_app         arg=程序名(notepad/calc/explorer/chrome/edge/vscode/记事本等)\n"
    "close_app        arg=进程名(notepad.exe等)\n"
    "type_text        arg=要输入的文字\n"
    "hotkey           arg=组合键，如\"win+d\" \"alt+tab\" \"win+e\" \"ctrl+s\"\n"
    "lock_screen      arg=\"\"\n"
    "volume           arg=\"up\"|\"down\"|\"mute\"\n"
    "media            arg=\"play_pause\"|\"next\"|\"prev\"\n"
    "screenshot       arg=\"\"\n"
    "mouse_move       arg=\"x,y\"  归一化坐标 0~1\n"
    "mouse_click      arg=\"x,y\"  左键单击\n"
    "mouse_rightclick arg=\"x,y\"  右键单击\n"
    "mouse_dblclick   arg=\"x,y\"  双击\n"
    "mouse_scroll     arg=\"up\"|\"down\"\n"
    "mouse_click_dryrun arg=\"x,y\"  标记不点击\n"
    "none             arg=\"\"  只对话不操作\n"
    "\n重要规则：\n"
    "1. 你看不到屏幕，无法定位具体按钮。因此：\n"
    "   - 优先用 hotkey（win+e 资源管理器、win+d 显示桌面、alt+f4 关窗口等）\n"
    "   - 优先用 open_app 打开程序\n"
    "   - 优先用 type_text 直接打字，不用模拟点击输入框\n"
    "2. 只有当用户明确给出坐标或说\"点屏幕中间/左上/右下\"时，才用鼠标动作：\n"
    "   - 屏幕中心(0.5,0.5) 左上(0.0,0.0) 右上(1.0,0.0)\n"
    "   - 左下(0.0,1.0) 右下(1.0,1.0) 上中(0.5,0.0) 下中(0.5,1.0)\n"
    "3. 如果用户要做的事必须有屏幕上下文而你无法判断，就返回 action=\"none\"，"
    "   并在 reply 里告诉用户\"我看不到屏幕，请告诉我具体坐标或用快捷键\"。\n"
    "不要输出解释，只要那一行 JSON。";

static std::string llm_plan(const std::string& user_text) {
    std::string body = "{";
    body += "\"model\":\"" + MODEL + "\",";
    body += "\"messages\":[";
    body += "{\"role\":\"system\",\"content\":\"" + json_escape(SYS_PROMPT) + "\"},";
    body += "{\"role\":\"user\",\"content\":\"" + json_escape(user_text) + "\"}";
    body += "],\"temperature\":0}";

    std::string resp = https_post(API_HOST, API_PATH, body, API_KEY);
    size_t mp = resp.find("\"message\"");
    if (mp != std::string::npos)
        return json_get_string(resp.substr(mp), "content");
    return json_get_string(resp, "content");
}

// ===== 键盘模拟 =====
static std::vector<WORD> parse_hotkey(const std::string& s) {
    std::vector<WORD> out;
    std::string cur;
    for (size_t i = 0; i <= s.size(); i++) {
        if (i == s.size() || s[i] == '+') {
            std::string t;
            for (char c : cur) t += (char)tolower((unsigned char)c);
            if (t == "win") out.push_back(VK_LWIN);
            else if (t == "alt") out.push_back(VK_MENU);
            else if (t == "ctrl" || t == "control") out.push_back(VK_CONTROL);
            else if (t == "shift") out.push_back(VK_SHIFT);
            else if (t == "tab") out.push_back(VK_TAB);
            else if (t == "enter") out.push_back(VK_RETURN);
            else if (t == "esc") out.push_back(VK_ESCAPE);
            else if (t == "space") out.push_back(VK_SPACE);
            else if (t.size() == 1) out.push_back((WORD)toupper((unsigned char)t[0]));
            cur.clear();
        } else cur += s[i];
    }
    return out;
}

static void send_unicode(const std::wstring& w) {
    std::vector<INPUT> ins;
    for (wchar_t c : w) {
        INPUT in = {};
        in.type = INPUT_KEYBOARD;
        in.ki.wScan = c;
        in.ki.dwFlags = KEYEVENTF_UNICODE;
        ins.push_back(in);
        in.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        ins.push_back(in);
    }
    if (!ins.empty()) SendInput((UINT)ins.size(), ins.data(), sizeof(INPUT));
}

static void send_hotkey(const std::vector<WORD>& vks) {
    std::vector<INPUT> ins;
    for (WORD vk : vks) {
        INPUT in = {}; in.type = INPUT_KEYBOARD; in.ki.wVk = vk;
        ins.push_back(in);
    }
    for (auto it = vks.rbegin(); it != vks.rend(); ++it) {
        INPUT in = {}; in.type = INPUT_KEYBOARD;
        in.ki.wVk = *it; in.ki.dwFlags = KEYEVENTF_KEYUP;
        ins.push_back(in);
    }
    if (!ins.empty()) SendInput((UINT)ins.size(), ins.data(), sizeof(INPUT));
}

// ===== 鼠标模拟 =====
static void mouse_move_abs(int x, int y) {
    int W = GetSystemMetrics(SM_CXSCREEN);
    int H = GetSystemMetrics(SM_CYSCREEN);
    if (W < 2 || H < 2) return;
    int nx = (int)((double)x * 65535.0 / (W - 1));
    int ny = (int)((double)y * 65535.0 / (H - 1));
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dx = nx;
    in.mi.dy = ny;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    SendInput(1, &in, sizeof(INPUT));
    Sleep(20);
}

static void mouse_click_at(int x, int y, int button) {
    mouse_move_abs(x, y);
    INPUT in[2] = {};
    in[0].type = INPUT_MOUSE;
    in[1].type = INPUT_MOUSE;
    if (button == 0) {
        in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    } else if (button == 1) {
        in[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
        in[1].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
    } else {
        in[0].mi.dwFlags = MOUSEEVENTF_MIDDLEDOWN;
        in[1].mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
    }
    SendInput(2, in, sizeof(INPUT));
}

static void mouse_dblclick_at(int x, int y) {
    mouse_click_at(x, y, 0);
    Sleep(60);
    mouse_click_at(x, y, 0);
}

static void mouse_scroll_dir(bool up) {
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_WHEEL;
    in.mi.mouseData = up ? 120 * 3 : -120 * 3;
    SendInput(1, &in, sizeof(INPUT));
}

static bool parse_ratio_xy(const std::string& arg, int& px, int& py) {
    size_t comma = arg.find(',');
    if (comma == std::string::npos) return false;
    double rx = atof(arg.substr(0, comma).c_str());
    double ry = atof(arg.substr(comma + 1).c_str());
    if (rx < 0) rx = 0; if (rx > 1) rx = 1;
    if (ry < 0) ry = 0; if (ry > 1) ry = 1;
    int W = GetSystemMetrics(SM_CXSCREEN);
    int H = GetSystemMetrics(SM_CYSCREEN);
    px = (int)(rx * (W - 1));
    py = (int)(ry * (H - 1));
    return true;
}

// ===== 执行动作 =====
static std::string run_action(const std::string& action, const std::string& arg) {
    auto it = ALLOWED.find(action);
    if (it == ALLOWED.end()) return "未知动作: " + action;
    if (!it->second) return "动作 " + action + " 已禁用";

    if (action == "open_app") {
        std::string cmd = APP_MAP.count(arg) ? APP_MAP[arg] : arg;
        std::string full = "cmd /c start \"\" \"" + cmd + "\"";
        WinExec(full.c_str(), SW_SHOW);
        return "已打开 " + arg;
    }
    if (action == "close_app") {
        std::string cmd = "taskkill /IM " + arg + " /F";
        WinExec(cmd.c_str(), SW_HIDE);
        return "已关闭 " + arg;
    }
    if (action == "type_text") {
        send_unicode(s2ws(arg));
        return "已输入 " + std::to_string(arg.size()) + " 字符";
    }
    if (action == "hotkey") {
        auto vks = parse_hotkey(arg);
        if (vks.empty()) return "热键解析失败: " + arg;
        send_hotkey(vks);
        return "已发送热键 " + arg;
    }
    if (action == "lock_screen") {
        WinExec("rundll32.exe user32.dll,LockWorkStation", SW_HIDE);
        return "已锁屏";
    }
    if (action == "volume") {
        WORD vk = VK_VOLUME_UP;
        if (arg == "down") vk = VK_VOLUME_DOWN;
        else if (arg == "mute") vk = VK_VOLUME_MUTE;
        send_hotkey({vk, vk, vk});
        return "音量 " + arg;
    }
    if (action == "media") {
        WORD vk = VK_MEDIA_PLAY_PAUSE;
        if (arg == "next") vk = VK_MEDIA_NEXT_TRACK;
        else if (arg == "prev") vk = VK_MEDIA_PREV_TRACK;
        send_hotkey({vk});
        return "媒体 " + arg;
    }
    if (action == "screenshot") {
        SYSTEMTIME st; GetLocalTime(&st);
        char path[MAX_PATH * 2];
        const char* up = getenv("USERPROFILE");
        if (!up) up = ".";
        sprintf(path, "%s\\cap_%04d%02d%02d_%02d%02d%02d.png",
            up, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        int W = GetSystemMetrics(SM_CXSCREEN);
        int H = GetSystemMetrics(SM_CYSCREEN);
        Bitmap bmp(W, H, PixelFormat32bppARGB);
        Graphics g(&bmp);
        g.CopyFromScreen(0, 0, 0, 0, Size(W, H));
        CLSID pngClsid;
        if (get_encoder_clsid(L"image/png", &pngClsid) >= 0) {
            std::wstring wpath = s2ws(path);
            bmp.Save(wpath.c_str(), &pngClsid, NULL);
            return std::string("已保存 ") + path;
        }
        return "截图失败";
    }
    if (action == "mouse_move") {
        int px, py;
        if (!parse_ratio_xy(arg, px, py)) return "坐标格式错误: " + arg;
        mouse_move_abs(px, py);
        return "鼠标移到 (" + std::to_string(px) + "," + std::to_string(py) + ")";
    }
    if (action == "mouse_click") {
        int px, py;
        if (!parse_ratio_xy(arg, px, py)) return "坐标格式错误: " + arg;
        mouse_click_at(px, py, 0);
        return "左键点击 (" + std::to_string(px) + "," + std::to_string(py) + ")";
    }
    if (action == "mouse_rightclick") {
        int px, py;
        if (!parse_ratio_xy(arg, px, py)) return "坐标格式错误: " + arg;
        mouse_click_at(px, py, 1);
        return "右键点击 (" + std::to_string(px) + "," + std::to_string(py) + ")";
    }
    if (action == "mouse_dblclick") {
        int px, py;
        if (!parse_ratio_xy(arg, px, py)) return "坐标格式错误: " + arg;
        mouse_dblclick_at(px, py);
        return "双击 (" + std::to_string(px) + "," + std::to_string(py) + ")";
    }
    if (action == "mouse_scroll") {
        bool up = (arg != "down");
        mouse_scroll_dir(up);
        return up ? "滚轮向上" : "滚轮向下";
    }
    if (action == "mouse_click_dryrun") {
        int px, py;
        if (!parse_ratio_xy(arg, px, py)) return "坐标格式错误: " + arg;
        mouse_move_abs(px, py);
        HDC hdc = GetDC(NULL);
        HBRUSH nullBr = (HBRUSH)GetStockObject(NULL_BRUSH);
        HPEN redPen = CreatePen(PS_SOLID, 3, RGB(255, 0, 0));
        SelectObject(hdc, nullBr); SelectObject(hdc, redPen);
        for (int r = 30; r > 10; r -= 3) {
            Ellipse(hdc, px - r, py - r, px + r, py + r);
            Sleep(80);
        }
        DeleteObject(redPen);
        ReleaseDC(NULL, hdc);
        return "已标记位置 (" + std::to_string(px) + "," + std::to_string(py) + ")，未点击";
    }
    return "";
}

// ===== 处理意图 =====
static std::string handle_intent(const std::string& text) {
    if (text.empty()) return "空指令";
    std::string content = llm_plan(text);
    std::string action = json_get_string(content, "action");
    std::string arg    = json_get_string(content, "arg");
    std::string reply  = json_get_string(content, "reply");

    if (action.empty() || action == "none") {
        return reply.empty() ? text : reply;
    }
    std::string exec_msg = run_action(action, arg);
    std::string out = reply;
    if (!exec_msg.empty()) {
        if (!out.empty()) out += " | ";
        out += exec_msg;
    }
    return out;
}

// ===== HTML 页面 =====
static const char* INDEX_HTML = R"HTML(<!DOCTYPE html>
<html lang="zh"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32-C3 LLM 控制台 (DeepSeek)</title>
<style>
body{font-family:system-ui;background:#111;color:#eee;margin:0;padding:20px;max-width:820px;margin:auto}
h1{color:#7ef;font-size:22px}
#log{background:#1c1c1c;border-radius:8px;padding:12px;height:56vh;overflow-y:auto;margin-bottom:10px;font-size:14px;white-space:pre-wrap}
.user{color:#8cf;margin:6px 0}
.ai{color:#9f9;margin:6px 0}
.err{color:#f88;margin:6px 0}
.bar{display:flex;gap:8px;margin-bottom:10px}
#in{flex:1;padding:10px;font-size:16px;border-radius:6px;border:none;background:#333;color:#eee}
button{padding:10px 18px;font-size:14px;border-radius:6px;background:#0a8;color:#fff;border:none;cursor:pointer}
button:hover{background:#0c9}
button.quick{background:#334;font-size:13px}
button.quick:hover{background:#445}
.quick-row{display:flex;flex-wrap:wrap;gap:8px;margin-bottom:6px}
.hint{color:#888;font-size:12px;margin-bottom:8px}
</style></head><body>
<h1>ESP32-C3 LLM 控制台（DeepSeek · 文字指令）</h1>
<div class="hint">DeepSeek 看不到屏幕，用文字描述动作，例如：打开记事本 / 显示桌面 / 在光标处输入 hello / 点屏幕中心 /  点(0.3, 0.7)</div>
<div id="log"></div>
<div class="bar">
<input id="in" placeholder="输入文字指令，回车发送" autofocus>
<button onclick="send()">发送</button>
</div>
<div class="quick-row">
<b style="color:#7ef;font-size:12px;align-self:center;width:100%">常用动作</b>
<button class="quick" onclick="quick('open_app:notepad')">开记事本</button>
<button class="quick" onclick="quick('open_app:mspaint')">开画图</button>
<button class="quick" onclick="quick('lock_screen')">锁屏</button>
<button class="quick" onclick="quick('hotkey:win+d')">显示桌面</button>
<button class="quick" onclick="quick('hotkey:alt+tab')">切窗口</button>
<button class="quick" onclick="quick('screenshot')">截图</button>
<button class="quick" onclick="quick('volume:mute')">静音</button>
</div>
<div class="quick-row">
<b style="color:#7ef;font-size:12px;align-self:center;width:100%">鼠标预设位置（点一下试试）</b>
<button class="quick" onclick="quick('mouse_click:0.5,0.5')">点中心</button>
<button class="quick" onclick="quick('mouse_click:0.0,0.0')">点左上</button>
<button class="quick" onclick="quick('mouse_click:1.0,0.0')">点右上</button>
<button class="quick" onclick="quick('mouse_click:0.0,1.0')">点左下</button>
<button class="quick" onclick="quick('mouse_click:1.0,1.0')">点右下</button>
<button class="quick" onclick="quick('mouse_click_dryrun:0.5,0.5')">标记中心</button>
</div>
<script>
const log = document.getElementById('log');
const inp = document.getElementById('in');
function append(s, c) {
  const d = document.createElement('div');
  d.className = c; d.textContent = s;
  log.appendChild(d); log.scrollTop = 1e9; return d;
}
async function send() {
  const text = inp.value.trim();
  if (!text) return;
  append('你：' + text, 'user');
  inp.value = '';
  const think = append('处理中...', 'ai');
  try {
    const r = await fetch('/api/exec', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: 'text=' + encodeURIComponent(text)
    });
    const j = await r.json();
    think.textContent = '结果：' + (j.reply || '(无回复)');
  } catch (e) {
    think.textContent = 'ERROR: ' + e;
    think.className = 'err';
  }
}
async function quick(cmd) {
  append('快捷: ' + cmd, 'user');
  const think = append('执行中...', 'ai');
  try {
    const r = await fetch('/api/quick?cmd=' + encodeURIComponent(cmd));
    const j = await r.json();
    think.textContent = '结果：' + (j.reply || '(无回复)');
  } catch (e) {
    think.textContent = 'ERROR: ' + e;
    think.className = 'err';
  }
}
inp.addEventListener('keydown', e => { if (e.key === 'Enter') send(); });
</script></body></html>
)HTML";

// ===== HTTP 响应 =====
static void send_response(SOCKET c, int code, const char* ctype,
                          const std::string& body) {
    std::string hdr = "HTTP/1.1 ";
    if (code == 200) hdr += "200 OK\r\n";
    else if (code == 400) hdr += "400 Bad Request\r\n";
    else if (code == 404) hdr += "404 Not Found\r\n";
    else hdr += "500 Internal Server Error\r\n";
    hdr += "Content-Type: " + std::string(ctype) + "\r\n";
    hdr += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    hdr += "Connection: close\r\n\r\n";
    send(c, hdr.c_str(), (int)hdr.size(), 0);
    send(c, body.c_str(), (int)body.size(), 0);
}

static void send_json(SOCKET c, const std::string& reply) {
    std::string body = "{\"reply\":\"" + json_escape(reply) + "\"}";
    send_response(c, 200, "application/json; charset=utf-8", body);
}

// ===== 解析 HTTP 请求 =====
struct HttpReq {
    std::string method;
    std::string path;
    std::string body;
};

static bool read_http_req(SOCKET c, HttpReq& req) {
    std::string data;
    char buf[4096];
    size_t header_end = std::string::npos;

    while (header_end == std::string::npos) {
        int n = recv(c, buf, sizeof(buf), 0);
        if (n <= 0) return false;
        data.append(buf, n);
        header_end = data.find("\r\n\r\n");
        if (data.size() > 65536) return false;
    }

    std::string headers = data.substr(0, header_end);
    req.body = data.substr(header_end + 4);

    int cl = 0;
    size_t clp = headers.find("Content-Length:");
    if (clp == std::string::npos) clp = headers.find("content-length:");
    if (clp != std::string::npos) {
        cl = atoi(headers.c_str() + clp + 15);
    }

    while ((int)req.body.size() < cl) {
        int n = recv(c, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.body.append(buf, n);
    }

    size_t sp1 = headers.find(' ');
    size_t sp2 = headers.find(' ', sp1 + 1);
    if (sp1 == std::string::npos) return false;
    req.method = headers.substr(0, sp1);
    req.path = headers.substr(sp1 + 1, sp2 - sp1 - 1);
    return true;
}

// ===== 处理 HTTP 请求 =====
static void handle_http(SOCKET c) {
    HttpReq req;
    if (!read_http_req(c, req)) return;

    printf("[HTTP] %s %s\n", req.method.c_str(), req.path.c_str());

    if (req.method == "GET" && (req.path == "/" || req.path == "/index.html")) {
        send_response(c, 200, "text/html; charset=utf-8", INDEX_HTML);
        return;
    }

    if (req.method == "POST" && req.path == "/api/exec") {
        std::string text;
        if (req.body.rfind("text=", 0) == 0) {
            text = url_decode(req.body.substr(5));
        }
        printf("[EXEC] %s\n", text.c_str());
        std::string reply = handle_intent(text);
        printf("[REPLY] %s\n", reply.c_str());
        send_json(c, reply);
        return;
    }

    if (req.method == "GET" && req.path.rfind("/api/quick", 0) == 0) {
        std::string cmd;
        size_t q = req.path.find("cmd=");
        if (q != std::string::npos) {
            cmd = url_decode(req.path.substr(q + 4));
        }
        printf("[QUICK] %s\n", cmd.c_str());

        std::string reply;
        if (cmd == "lock_screen")             reply = run_action("lock_screen", "");
        else if (cmd == "screenshot")         reply = run_action("screenshot", "");
        else if (cmd.rfind("open_app:", 0) == 0)
            reply = run_action("open_app", cmd.substr(9));
        else if (cmd.rfind("hotkey:", 0) == 0)
            reply = run_action("hotkey", cmd.substr(7));
        else if (cmd.rfind("volume:", 0) == 0)
            reply = run_action("volume", cmd.substr(7));
        else if (cmd.rfind("media:", 0) == 0)
            reply = run_action("media", cmd.substr(6));
        else if (cmd.rfind("mouse_click:", 0) == 0)
            reply = run_action("mouse_click", cmd.substr(12));
        else if (cmd.rfind("mouse_rightclick:", 0) == 0)
            reply = run_action("mouse_rightclick", cmd.substr(17));
        else if (cmd.rfind("mouse_dblclick:", 0) == 0)
            reply = run_action("mouse_dblclick", cmd.substr(15));
        else if (cmd.rfind("mouse_move:", 0) == 0)
            reply = run_action("mouse_move", cmd.substr(11));
        else if (cmd.rfind("mouse_scroll:", 0) == 0)
            reply = run_action("mouse_scroll", cmd.substr(13));
        else if (cmd.rfind("mouse_click_dryrun:", 0) == 0)
            reply = run_action("mouse_click_dryrun", cmd.substr(19));
        else reply = "未知快捷命令: " + cmd;

        printf("[REPLY] %s\n", reply.c_str());
        send_json(c, reply);
        return;
    }

    send_response(c, 404, "text/plain", "not found");
}

// ===== UDP 线程（C3 按 OK 触发）=====
static SOCKET g_udp = INVALID_SOCKET;
static DWORD WINAPI udp_thread(LPVOID) {
    char buf[2048];
    while (true) {
        sockaddr_in from;
        int fl = sizeof(from);
        int n = recvfrom(g_udp, buf, sizeof(buf) - 1, 0, (sockaddr*)&from, &fl);
        if (n <= 0) continue;
        buf[n] = 0;
        std::string text(buf, n);
        char ip[32];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        printf("[UDP %s] %s\n", ip, text.c_str());

        std::string reply;
        if (text == "C") {
            WinExec("cmd /c start http://localhost:8080", SW_SHOW);
            reply = "已打开网页";
        }
        else if (text == "lock_screen")     reply = run_action("lock_screen", "");
        else if (text.rfind("open_app:", 0) == 0)
            reply = run_action("open_app", text.substr(9));
        else if (text.rfind("hotkey:", 0) == 0)
            reply = run_action("hotkey", text.substr(7));
        else reply = "未知命令: " + text;

        sockaddr_in dst = {};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(9998);
        dst.sin_addr = from.sin_addr;
        sendto(g_udp, reply.c_str(), (int)reply.size(), 0, (sockaddr*)&dst, sizeof(dst));
    }
    return 0;
}

// ===== 主 =====
int main() {
    SetProcessDPIAware();
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);

    GdiplusStartupInput gi;
    ULONG_PTR gToken;
    GdiplusStartup(&gToken, &gi, NULL);

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    g_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in ua = {};
    ua.sin_family = AF_INET;
    ua.sin_port = htons(UDP_PORT);
    ua.sin_addr.s_addr = INADDR_ANY;
    bind(g_udp, (sockaddr*)&ua, sizeof(ua));
    CreateThread(NULL, 0, udp_thread, NULL, 0, NULL);

    SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));
    sockaddr_in sa = {};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(HTTP_PORT);
    sa.sin_addr.s_addr = INADDR_ANY;
    if (bind(srv, (sockaddr*)&sa, sizeof(sa)) != 0) {
        printf("bind %d failed (port in use?)\n", HTTP_PORT);
        return 1;
    }
    listen(srv, 5);

    printf("========================================\n");
    printf("ESP32-C3 LLM PC Agent (DeepSeek Web UI)\n");
    printf("========================================\n");
    printf("Open in browser:  http://localhost:%d\n", HTTP_PORT);
    printf("UDP %d listening (C3 OK key -> open browser)\n", UDP_PORT);
    printf("Press Ctrl+C to exit.\n\n");

    while (true) {
        sockaddr_in cli;
        int cl = sizeof(cli);
        SOCKET c = accept(srv, (sockaddr*)&cli, &cl);
        if (c == INVALID_SOCKET) continue;
        handle_http(c);
        closesocket(c);
    }

    GdiplusShutdown(gToken);
    WSACleanup();
    return 0;
}
