/**
 * @file APP_Provision.cpp
 * @brief APP 层 WiFi 配网模式实现
 *
 * 支持 AP 模式、DNS 劫持（Captive Portal）和异步 HTTP 配网页面。
 * 配网流程：启动 AP → 用户连接 → 扫描 WiFi → 提交凭证 → STA 验证 → 保存 NVS → 关闭 AP。
 */

#include "APP_Provision.h"
#include "BSP_Wifi.h"
#include "BSP_Nvs.h"
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {
    volatile APP_Provision::State s_state = APP_Provision::State::idle; ///< 当前配网状态
    volatile int32_t s_lastError = 0;                                   ///< 最近错误码（0=无错误）

    // ── AP 与网络配置 ──
    static const char* AP_SSID_PREFIX = "Magic-Clock-";   ///< AP 名称前缀
    static const char* AP_PASSWORD = "12345678";           ///< AP 密码（8 位）
    static const IPAddress AP_IP(192, 168, 4, 1);         ///< AP IP 地址
    static const IPAddress AP_GATEWAY(192, 168, 4, 1);    ///< AP 网关
    static const IPAddress AP_SUBNET(255, 255, 255, 0);   ///< AP 子网掩码
    static const uint16_t HTTP_PORT = 80;                  ///< HTTP 服务端口
    static const uint16_t DNS_PORT = 53;                   ///< DNS 服务端口

    // ── 临时凭据（验证通过后写入 NVS） ──
    static String s_tempSsid = "";       ///< 用户提交的 WiFi 名称
    static String s_tempPassword = "";   ///< 用户提交的 WiFi 密码

    // ── 扫描 / 连接任务 ──
    static TaskHandle_t s_scanTaskHandle = nullptr;    ///< 后台扫描任务句柄
    static TaskHandle_t s_connectTaskHandle = nullptr; ///< 后台连接任务句柄
    static volatile bool s_scanRunning = false;        ///< 扫描进行中标志
    static String s_scanJson = "[]";                   ///< 扫描结果 JSON 缓存

    // ── WiFi 扫描结果缓冲区 ──
    static const int MAX_SCAN_RESULTS = 20;  ///< 最大扫描结果数

    /**
     * @brief 扫描结果条目
     */
    struct ScanResult {
        String ssid;   ///< WiFi 名称
        int rssi;      ///< 信号强度（dBm）
    };
    static ScanResult s_scanResults[MAX_SCAN_RESULTS]; ///< 扫描结果数组
    static int s_scanCount = 0;                        ///< 有效扫描结果数

    // ── HTTP/DNS 服务实例 ──
    AsyncWebServer* s_webServer = nullptr;   ///< 异步 HTTP 服务器实例
    DNSServer* s_dnsServer = nullptr;        ///< DNS 服务器实例

    /**
     * @brief 后台连接任务：验证 STA 凭证并完成配网收尾
     * @param[in] pv 任务参数
     */
    static void provisionConnectTask(void* pv);

    /**
     * @brief 根据 ESP32 芯片 MAC 地址后两字节生成唯一 AP 名称
     * @return AP SSID 字符串（格式 "Magic-Clock-XXXX"）
     */
    String buildApSsid() {
        uint64_t chipMac = ESP.getEfuseMac();
        uint16_t tailHex = static_cast<uint16_t>(chipMac & 0xFFFF);
        char buf[32];
        snprintf(buf, sizeof(buf), "%s%04X", AP_SSID_PREFIX, tailHex);
        return String(buf);
    }

    /**
     * @brief 转义 JSON 字符串中的特殊字符
     * @param [in] input 原始字符串
     * @return 转义后的安全 JSON 字符串
     */
    String escapeJsonString(const String& input) {
        String output;
        output.reserve(input.length() + 8);
        for (size_t i = 0; i < input.length(); ++i) {
            char c = input[i];
            switch (c) {
                case '\\': output += "\\\\"; break;
                case '"': output += "\\\""; break;
                case '\b': output += "\\b"; break;
                case '\f': output += "\\f"; break;
                case '\n': output += "\\n"; break;
                case '\r': output += "\\r"; break;
                case '\t': output += "\\t"; break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) {
                        output += ' ';
                    } else {
                        output += c;
                    }
                    break;
            }
        }
        return output;
    }

    /**
     * @brief 从缓冲区构建扫描结果 JSON 数组
     * @param [in] n 扫描到的网络数量
     * @return JSON 数组字符串
     */
    String buildScanJson(int n) {
        String json = "[";
        int count = (n > MAX_SCAN_RESULTS) ? MAX_SCAN_RESULTS : n;
        for (int i = 0; i < count; ++i) {
            if (i > 0) json += ",";
            json += "{\"ssid\":\"" + escapeJsonString(s_scanResults[i].ssid) + "\",\"rssi\":" + String(s_scanResults[i].rssi) + "}";
        }
        json += "]";
        return json;
    }

    /**
     * @brief 后台扫描任务：收集 WiFi 列表并缓存结果
     * @param [in] pv 任务参数（未使用）
     */
    static void provisionScanTask(void* pv) {
        (void)pv;
        
        // 给 WiFi 无线电一些时间准备
        vTaskDelay(pdMS_TO_TICKS(500));

        // 这里在独立任务内执行扫描，HTTP 请求已经立即返回，不会阻塞网页交互
        // 使用显式参数：async=false（同步扫描以获取完整结果），show_hidden=true，timeout=10000ms
        int n = WiFi.scanNetworks(false, true, 10000);
        
        if (n < 0) {
            s_scanJson = "[]";
            s_scanCount = 0;
        } else if (n == 0) {
            s_scanJson = "[]";
            s_scanCount = 0;
        } else {
            // 立即保存扫描结果到本地缓冲区，避免跨任务丢失
            s_scanCount = (n > MAX_SCAN_RESULTS) ? MAX_SCAN_RESULTS : n;
            for (int i = 0; i < s_scanCount; ++i) {
                s_scanResults[i].ssid = WiFi.SSID(i);
                s_scanResults[i].rssi = WiFi.RSSI(i);
            }
            s_scanJson = buildScanJson(n);
        }

        s_scanRunning = false;
        s_scanTaskHandle = nullptr;
        vTaskDelete(nullptr);
    }

    /**
     * @brief 后台连接任务：验证 STA 凭证、保存到 NVS、关闭 AP 并切回 STA 模式
     * @param [in] pv 任务参数（未使用）
     */
    static void provisionConnectTask(void* pv) {
        (void)pv;
        printf("APP_Provision: 开始 STA 连接验证 (SSID=%s)\n", s_tempSsid.c_str());

        // 断开已有 STA 连接
        WiFi.disconnect(true);
        vTaskDelay(pdMS_TO_TICKS(500));

        // 切换到 AP_STA 模式并启动 STA 连接
        WiFi.mode(WIFI_AP_STA);
        WiFi.begin(s_tempSsid.c_str(), s_tempPassword.c_str());

        // 等待连接，超时 20 秒
        const uint32_t timeout = 20000;
        uint32_t startMs = millis();
        bool connected = false;

        while (millis() - startMs < timeout) {
            if (WiFi.status() == WL_CONNECTED) {
                connected = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(500));
        }

        if (!connected) {
            printf("APP_Provision: STA 连接失败（超时）\n");
            s_state = APP_Provision::State::failed;
            s_lastError = 1;
            s_connectTaskHandle = nullptr;
            vTaskDelete(nullptr);
            return;
        }

        // 等待获取 IP，超时 5 秒
        startMs = millis();
        bool hasIp = false;
        while (millis() - startMs < 5000) {
            if (WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
                hasIp = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(200));
        }

        if (!hasIp) {
            printf("APP_Provision: 获取 IP 失败\n");
            s_state = APP_Provision::State::failed;
            s_lastError = 5;
            s_connectTaskHandle = nullptr;
            vTaskDelete(nullptr);
            return;
        }

        // 连接成功
        printf("APP_Provision: STA 连接成功, IP=%s\n", WiFi.localIP().toString().c_str());

        // 将凭证保存到 NVS
        Preferences* prefs = BSP_Nvs::getPreferences();
        if (prefs) {
            prefs->putString("wifi_ssid", s_tempSsid);
            prefs->putString("wifi_pass", s_tempPassword);
            printf("APP_Provision: 凭证已保存到 NVS\n");
        }

        // 连接成功后立即启动 NTP 时间同步（中国时区 UTC+8）
        BSP_Wifi::startNTP("pool.ntp.org", 8 * 3600, 0);
        printf("APP_Provision: NTP 时间同步已启动\n");

        s_state = APP_Provision::State::success;
        s_lastError = 0;

        // 等待 2 秒后关闭 AP
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (s_webServer) {
            s_webServer->end();
            delete s_webServer;
            s_webServer = nullptr;
        }
        if (s_dnsServer) {
            s_dnsServer->stop();
            delete s_dnsServer;
            s_dnsServer = nullptr;
        }
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        printf("APP_Provision: AP 已关闭，设备切换到 STA 模式\n");

        s_connectTaskHandle = nullptr;
        vTaskDelete(nullptr);
    }

    /**
     * @brief HTTP 处理函数：获取 WiFi 扫描结果（首次请求时触发后台扫描）
     * @param [in] request HTTP 请求对象
     */
    void handleScanWifi(AsyncWebServerRequest* request) {
        // 第一次请求时启动后台扫描任务，后续请求只返回缓存结果
        if (!s_scanRunning && s_scanTaskHandle == nullptr && s_scanCount == 0) {
            s_scanRunning = true;
            s_scanJson = "[]";
            s_scanCount = 0;
            // ESP32-C3 为单核，使用 xTaskCreate
            BaseType_t res = xTaskCreate(
                provisionScanTask, "provScan", 4096, nullptr, 1, &s_scanTaskHandle
            );
            if (res != pdPASS) {
                s_scanRunning = false;
                s_scanTaskHandle = nullptr;
                s_lastError = -3;
                request->send(500, "application/json", "{\"scanning\":false,\"error\":-3,\"networks\":[]}");
                return;
            }
        }

        String json = "{\"scanning\":";
        json += (s_scanRunning ? "true" : "false");
        json += ",\"error\":" + String(s_lastError);
        json += ",\"networks\":" + s_scanJson + "}";
        request->send(200, "application/json", json);
    }

    /**
     * @brief HTTP 处理函数：接收用户提交的 SSID 和密码，启动后台连接验证
     * @param [in] request HTTP 请求对象
     */
    void handleProvisionSubmit(AsyncWebServerRequest* request) {
        if (!request->hasParam("ssid", true) || !request->hasParam("password", true)) {
            request->send(400, "text/plain", "Missing SSID or password");
            return;
        }

        if (s_connectTaskHandle != nullptr || s_state == APP_Provision::State::connecting) {
            request->send(409, "application/json", "{\"status\":\"busy\"}");
            return;
        }

        s_tempSsid = request->getParam("ssid", true)->value();
        s_tempPassword = request->getParam("password", true)->value();

        // 标记为连接中，并在后台任务中验证 STA
        s_state = APP_Provision::State::connecting;
        s_lastError = 0;

        // ESP32-C3 为单核，使用 xTaskCreate
        BaseType_t res = xTaskCreate(
            provisionConnectTask, "provConnect", 4096, nullptr, 2, &s_connectTaskHandle
        );
        if (res != pdPASS) {
            printf("APP_Provision: failed to start connect task\n");
            s_state = APP_Provision::State::failed;
            s_lastError = -2;
            s_connectTaskHandle = nullptr;
            request->send(500, "application/json", "{\"status\":\"failed\",\"error\":-2}");
            return;
        }

        request->send(200, "application/json", "{\"status\":\"connecting\"}");
    }

    /**
     * @brief HTTP 处理函数：查询配网状态与错误码
     * @param [in] request HTTP 请求对象
     */
    void handleProvisionStatus(AsyncWebServerRequest* request) {
        String json = "{\"state\":";
        switch (s_state) {
            case APP_Provision::State::idle: json += "\"idle\""; break;
            case APP_Provision::State::ap_running: json += "\"ap_running\""; break;
            case APP_Provision::State::connecting: json += "\"connecting\""; break;
            case APP_Provision::State::success: json += "\"success\""; break;
            case APP_Provision::State::failed: json += "\"failed\""; break;
        }
        json += ",\"error\":" + String(s_lastError) + "}";
        request->send(200, "application/json", json);
    }

    /**
     * @brief HTTP 处理函数：返回配网页面 HTML
     * @param [in] request HTTP 请求对象
     */
    void handleRoot(AsyncWebServerRequest* request) {
        String html = 
            "<!DOCTYPE html><html><head>"
            "<meta charset=\"UTF-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
            "<title>Magic Clock WiFi Setup</title>"
            "<style>"
            "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);min-height:100vh;margin:0;padding:20px;display:flex;justify-content:center;align-items:center}"
            ".c{background:white;border-radius:12px;box-shadow:0 10px 40px rgba(0,0,0,0.2);max-width:500px;padding:30px;width:100%}"
            "h1{color:#333;margin-top:0;text-align:center;font-size:24px}"
            ".s{display:none}.s.a{display:block}"
            "p{color:#666;font-size:14px;margin:15px 0}"
            "input{width:100%;padding:12px;margin:10px 0;border:2px solid #e0e0e0;border-radius:6px;font-size:14px;box-sizing:border-box;transition:border-color 0.3s}"
            "input:focus{outline:0;border-color:#667eea}"
            "button{background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);color:white;padding:12px;margin:10px 0;border:0;border-radius:6px;width:100%;cursor:pointer;font-size:14px;font-weight:600;transition:transform 0.2s,box-shadow 0.2s}"
            "button:hover{transform:translateY(-2px);box-shadow:0 5px 15px rgba(102,126,234,0.4)}"
            "button:active{transform:translateY(0)}"
            ".btn-secondary{background:#f0f0f0;color:#333}"
            ".btn-secondary:hover{background:#e0e0e0;box-shadow:none}"
            ".ok{color:#4caf50;font-weight:600;text-align:center;font-size:16px}"
            ".e{color:#f44336;font-weight:600;text-align:center;font-size:16px}"
            ".warn{color:#ff9800;font-weight:600}"
            "ul{list-style:none;padding:0;margin:15px 0}"
            "li{padding:12px;margin:8px 0;border:2px solid #e0e0e0;border-radius:8px;cursor:pointer;transition:all 0.3s;display:flex;justify-content:space-between;align-items:center}"
            "li:hover{background:#f5f5f5;border-color:#667eea;box-shadow:0 2px 8px rgba(102,126,234,0.1)}"
            ".rssi{font-size:12px;color:#999;min-width:40px;text-align:right}"
            ".rssi.s1{color:#f44336}label{display:block;color:#999;font-size:12px;margin-top:10px;margin-bottom:5px}"
            ".spinner{border:3px solid #f3f3f3;border-top:3px solid #667eea;border-radius:50%;width:30px;height:30px;animation:spin 1s linear infinite;margin:20px auto}"
            "@keyframes spin{0%{transform:rotate(0deg)}100%{transform:rotate(360deg)}}"
            ".status{text-align:center;color:#666;margin:15px 0}"
            ".btn-row{display:flex;gap:10px}"
            ".btn-row button{flex:1}"
            ".grp{margin:20px 0}"
            "</style></head><body>"
            "<div class=\"c\">"
            "<h1>Magic Clock WiFi</h1>"
            "<div id=\"scan\" class=\"s a\"><p>Searching for networks...</p><div class=\"spinner\"></div><div class=\"status\" id=\"st\">Scanning...</div></div>"
            "<div id=\"list\" class=\"s\"><p>Available Networks:</p><ul id=\"l\"></ul><button onclick=\"scan()\">Refresh</button></div>"
            "<div id=\"pwd\" class=\"s\"><label for=\"ss\">Network:</label><div style=\"padding:10px;background:#f5f5f5;border-radius:6px;margin:10px 0\" id=\"ss\"></div>"
            "<label for=\"p\">Password:</label><input type=\"password\" id=\"p\" placeholder=\"Enter WiFi password\" autocomplete=\"off\">"
            "<button onclick=\"submit()\">Connect</button>"
            "<button class=\"btn-secondary\" onclick=\"show('list')\">Back</button></div>"
            "<div id=\"prog\" class=\"s\"><p>Connecting to network...</p><div class=\"spinner\"></div><div class=\"status\" id=\"pm\">Initializing...</div></div>"
            "<div id=\"res\" class=\"s\"><div id=\"rm\"></div><button onclick=\"location.reload()\">Try Again</button></div>"
            "</div>"
            "<script>"
            "var ss=\"\";function show(id){var e=document.querySelectorAll('.s');for(var i=0;i<e.length;i++)e[i].classList.remove('a');document.getElementById(id).classList.add('a');}"
            "function getSigStr(r){return r>=-50?'●●●●●':r>=-60?'●●●●○':r>=-70?'●●●○○':r>=-80?'●●○○○':'●○○○○';}"
            "function renderNetworks(n){var l=document.getElementById('l');l.innerHTML='';if(!n||n.length===0){l.innerHTML='<li>No networks found</li>';show('list');return;}n.sort((a,b)=>b.rssi-a.rssi);n.forEach(function(x){var li=document.createElement('li');var sig=getSigStr(x.rssi);li.innerHTML='<span>'+x.ssid+'</span><span class=\"rssi\">'+sig+' '+x.rssi+'dBm</span>';li.onclick=function(){ss=x.ssid;document.getElementById('ss').textContent=ss;document.getElementById('p').value='';document.getElementById('p').focus();show('pwd');};l.appendChild(li);});show('list');}"
            "function scan(){show('scan');fetch('/api/provision/scan').then(function(r){return r.json();}).then(function(d){console.log('Scan response:',d);if(d.scanning){document.getElementById('st').textContent='Searching... ('+d.networks.length+' networks)';setTimeout(scan,800);return;}if(!d.networks||d.networks.length===0){document.getElementById('st').textContent='No networks found';}renderNetworks(d.networks);}).catch(function(e){console.error('Scan error:',e);document.getElementById('st').textContent='Scan failed, retrying...';setTimeout(scan,1500);});}"
            "function submit(){var p=document.getElementById('p').value;if(!p){alert('Please enter password');return;}if(p.length<8){alert('Password must be at least 8 characters');return;}show('prog');var b=new URLSearchParams();b.append('ssid',ss);b.append('password',p);fetch('/api/provision/submit',{method:'POST',body:b}).then(function(){check();}).catch(function(){document.getElementById('rm').innerHTML='<div class=\"e\">Request failed</div>';show('res');});}"
            "function check(){setTimeout(function(){fetch('/api/provision/status').then(function(r){return r.json();}).then(function(d){if(d.state==='success'){document.getElementById('rm').innerHTML='<div class=\"ok\">✓ Connected!</div><p>Device is now online.</p>';show('res');}else if(d.state==='failed'){document.getElementById('rm').innerHTML='<div class=\"e\">✗ Connection failed</div><p>Check password and try again.</p>';show('res');}else{document.getElementById('pm').textContent=d.state;check();}}).catch(function(e){document.getElementById('pm').textContent='Error: '+e.message;setTimeout(check,2000);});},1000);}"
            "document.addEventListener('DOMContentLoaded',function(){scan();});"
            "</script>"
            "</body></html>";
        request->send(200, "text/html", html);
    }

    /**
     * @brief Captive Portal 处理函数：拦截所有域名请求，重定向到配网页面
     * @param [in] request HTTP 请求对象
     */
    void handleCaptivePortal(AsyncWebServerRequest* request) {
        request->redirect("http://192.168.4.1/");
    }

    /**
     * @brief 后台任务：STA 连接验证
     */
}

/**
 * @brief 初始化配网模块（预留扩展）
 */
void APP_Provision::begin() {
    // 预留：可在此加载已保存的凭证并尝试连接
    printf("APP_Provision: module initialized\n");
}

/**
 * @brief 启动配网模式：创建 AP、DNS 劫持、HTTP 服务器
 * @note 仅在 idle 状态下可启动，重复调用会被忽略
 */
void APP_Provision::startProvisioning() {
    if (s_state != State::idle) {
        printf("APP_Provision: already running (state=%d), ignoring\n", (int)s_state);
        return;
    }

    printf("APP_Provision: starting provisioning mode\n");

    // 启动 AP（需要 AP_STA 模式以启用 WiFi 扫描）
    String apSsid = buildApSsid();
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAPConfig(AP_IP, AP_GATEWAY, AP_SUBNET);
    bool ok = WiFi.softAP(apSsid.c_str(), AP_PASSWORD);
    if (!ok) {
        printf("APP_Provision: failed to start AP\n");
        s_lastError = -1;
        return;
    }
    printf("APP_Provision: AP started (SSID=%s, IP=192.168.4.1)\n", apSsid.c_str());

    // 启动 DNS 服务器（Captive Portal 劫持）
    if (s_dnsServer) delete s_dnsServer;
    s_dnsServer = new DNSServer();
    s_dnsServer->setErrorReplyCode(DNSReplyCode::NoError);
    s_dnsServer->start(DNS_PORT, "*", AP_IP);
    printf("APP_Provision: DNS server started\n");

    // 启动 HTTP 服务器
    if (s_webServer) delete s_webServer;
    s_webServer = new AsyncWebServer(HTTP_PORT);

    s_scanRunning = false;
    s_scanJson = "[]";
    s_scanCount = 0;
    s_scanTaskHandle = nullptr;
    s_connectTaskHandle = nullptr;

    s_webServer->on("/", HTTP_GET, handleRoot);
    s_webServer->on("/api/provision/scan", HTTP_GET, handleScanWifi);
    s_webServer->on("/api/provision/submit", HTTP_POST, handleProvisionSubmit);
    s_webServer->on("/api/provision/status", HTTP_GET, handleProvisionStatus);
    
    // Captive Portal 探测路径（未匹配的请求重定向到配网页面）
    s_webServer->onNotFound(handleCaptivePortal);

    s_webServer->begin();
    printf("APP_Provision: HTTP server started on port %d\n", HTTP_PORT);

    s_state = State::ap_running;
}

/**
 * @brief 停止配网模式：关闭 HTTP/DNS 服务、释放 AP、切回 STA 模式
 */
void APP_Provision::stopProvisioning() {
    printf("APP_Provision: stopping provisioning mode\n");

    if (s_webServer) {
        s_webServer->end();
        delete s_webServer;
        s_webServer = nullptr;
    }

    if (s_dnsServer) {
        s_dnsServer->stop();
        delete s_dnsServer;
        s_dnsServer = nullptr;
    }

    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);

    s_state = State::idle;
    s_lastError = 0;
}

/**
 * @brief 获取当前配网状态
 * @return State 枚举值
 */
APP_Provision::State APP_Provision::getState() {
    return s_state;
}

/**
 * @brief 获取最近错误码
 * @return 错误码（0=无错误）
 */
int32_t APP_Provision::getLastError() {
    return s_lastError;
}

/**
 * @brief 配网主循环：处理 DNS 请求（Captive Portal 劫持）
 * @note 需在主循环中周期性调用
 */
void APP_Provision::loop() {
    // 处理 DNS 请求（Captive Portal 劫持）
    if (s_dnsServer) {
        s_dnsServer->processNextRequest();
    }
}
