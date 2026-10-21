// ============================================================================
//  HudPortal.cpp — §124 熱點設定頁＋WiFi OTA 實作（設計見 HudPortal.h 檔頭）
// ============================================================================
#include "HudPortal.h"

#if HUD_WIFI_CONFIG

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Update.h>
#include <NimBLEDevice.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <stdarg.h>
#include <mbedtls/base64.h>

#include "HudConfig.h"
#include "BleDebug.h"
#include "TeslaSerial.h"

// ---- 生命週期旗標（pending 由任何核設；active 只由 taskReadSerial 寫）----
static volatile bool s_pending = false;
static volatile bool s_active = false;
static char     s_reason[24] = {0};

static char     s_ssid[40] = {0};
static char     s_pin[16] = {0};
static char     s_msg[96] = "待命";

static uint32_t s_last_http_ms = 0;
static uint32_t s_reboot_at_ms = 0;      // 0＝未排程；非 0＝到點即 esp_restart()

static WebServer*   s_server = nullptr;
static DNSServer*   s_dns = nullptr;
static TaskHandle_t s_task = nullptr;

// ---- OTA 狀態機（chunked base64，見 /api/ota_* 註解）----
static bool     s_ota_open = false;
static uint32_t s_ota_total = 0;
static uint32_t s_ota_written = 0;
static uint32_t s_ota_next_index = 0;
static uint8_t  s_chunk[1024];           // 解碼後暫存（.bss 1 KB，唔使逐塊 malloc）

static const uint32_t kPortalIdleTimeoutMs = 300000u;   // 5 分鐘冇 HTTP ⇒ 重啟返正常
static const uint16_t kPortalHttpPort = 80;
static const uint16_t kPortalOtaChunkBytes = 768;        // 網頁切片大小（base64 後 ~1 KB）

static void portalRegisterRoutes();
static void portalTask(void*);

static uint32_t portalNowMs() { return (uint32_t)millis(); }

static void portalLog(const char* fmt, ...) {
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    Serial.println(line);
}

static void portalSetMsg(const char* m) {
    strncpy(s_msg, m ? m : "", sizeof(s_msg) - 1);
    s_msg[sizeof(s_msg) - 1] = '\0';
}

static void portalScheduleReboot(const char* why, uint32_t delayMs) {
    portalSetMsg(why);
    s_reboot_at_ms = portalNowMs() + delayMs;
    portalLog("[CFG] reboot in %u ms: %s", (unsigned)delayMs, why);
}

// 極简 JSON 產生器：全部回給網頁嘅物件都係 {ok, ...}，欄位少 ⇒ 唔使引入 ArduinoJson
struct Jout {
    String s;
    void begin(bool ok) { s = "{\"ok\":"; s += (ok ? "true" : "false"); }
    void num(const char* k, uint32_t v) { s += ",\""; s += k; s += "\":"; s += String((long)v); }
    void str(const char* k, const String& v) { s += ",\""; s += k; s += "\":\""; s += v; s += "\""; }
    void send() { s += "}"; if (s_server) s_server->send(200, "application/json", s); }
};

// ==============================================================================
// 進入：閂 BLE 鏈 → 起 AP → captive DNS → HTTP → portal task
// ==============================================================================
static void portalBuildApIdentity() {
    uint8_t mac[6] = {0};
    // SSID 加尾兩 byte ⇒ 枱架兩塊板唔會撞名；QR 內容跟住實際 SSID，唔使人手改。
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ssid, sizeof(s_ssid), "TITA-HUD-CONFIG-%02X%02X", mac[4], mac[5]);

    // PIN：每次進入隨機 8 位，只存 RAM（唔入 NVS）；字集去掉易混 0/O/1/I。
    static const char kAlpha[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    for (uint8_t i = 0; i < 8; i++) {
        s_pin[i] = kAlpha[esp_random() % (sizeof(kAlpha) - 1)];
    }
    s_pin[8] = '\0';
}

static void portalEnterNow() {
    s_active = true;
    s_last_http_ms = portalNowMs();

    Serial.printf("[CFG] === config mode === reason=%s\n", s_reason);

    // ① 閂埋所有 BLE 使用點，先可以交還控制器記憶體俾 WiFi。
    //    順序紅線：bleDebugInvalidate（清 dangling 指標）→ teslaSetRadioPaused
    //    → NimBLEDevice::deinit。反咗就會喺 diag／渲染路徑碰到已釋放嘅特徵物件。
    bleDebugInvalidate();
    teslaSetRadioPaused(true);
    NimBLEDevice::deinit(true);
    Serial.println("[CFG] BLE released (car link paused; USB injection still works)");

    // ② AP＋WPA2
    portalBuildApIdentity();
    WiFi.persistent(false);              // 唔准 WiFi 自己寫 NVS（NVS 嗰塊由我哋 own）
    WiFi.mode(WIFI_MODE_AP);
    WiFi.setSleep(false);                // 省電模式會令首包延遲抖到數百 ms（同渲染任務同核）
    if (!WiFi.softAP(s_ssid, s_pin, 1, false, 4)) {
        Serial.println("[CFG] FATAL: softAP failed -> abort config mode");
        s_active = false;
        teslaSetRadioPaused(false);      // 還返閘：BLE 已 deinit，等下次重啟先恢復
        portalSetMsg("熱點啟動失敗");
        return;
    }
    const IPAddress apIp(192, 168, 4, 1);
    WiFi.softAPConfig(apIp, apIp, IPAddress(255, 255, 255, 0));
    Serial.printf("[CFG] AP up ssid=%s\n", s_ssid);

    // ③ captive portal：任何域名都解析返本機 ⇒ 手機連上彈嘅係我哋嘅頁
    s_dns = new (std::nothrow) DNSServer();
    if (s_dns) {
        s_dns->setErrorReplyCode(DNSReplyCode::NoError);
        s_dns->start(53, "*", apIp);
    }

    // ④ HTTP
    s_server = new (std::nothrow) WebServer(kPortalHttpPort);
    if (!s_server) {
        Serial.println("[CFG] FATAL: no heap for WebServer");
        s_active = false;
        teslaSetRadioPaused(false);      // 還返閘：同上——唔還就成條 BLE 死到重啟
        WiFi.softAPdisconnect(true);     // AP 已起緊 ⇒ 唔准留低一個冇網頁嘅熱點
        portalSetMsg("記憶體唔夠啟動網頁");
        return;
    }
    portalRegisterRoutes();

    // ⑤ task：Core 1、pri 3（低過 taskReadSerial 5／TaskDisplay 4 ⇒ 唔抢渲染時間片）。
    //    stack 8192 同 TaskDisplay 同級：Update.write／base64／String 全部喺呢度行。
    if (xTaskCreatePinnedToCore(portalTask, "hudPortal", 8192, nullptr, 3, &s_task, 1) != pdPASS) {
        s_task = nullptr;
        Serial.println("[CFG] FATAL: portal task create failed（內部 RAM 唔夠）");
        s_active = false;
        teslaSetRadioPaused(false);      // 還返閘：同上
        WiFi.softAPdisconnect(true);
        portalSetMsg("啟動失敗：內部 RAM 唔夠");
        return;
    }
    portalSetMsg("等手機連熱點");
    Serial.printf("[CFG] portal up: internal_free=%u psram_free=%u min_block=%u\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

void hudPortalRequest(const char* reason) {
    if (s_active || s_pending) return;
    strncpy(s_reason, reason ? reason : "?", sizeof(s_reason) - 1);
    s_reason[sizeof(s_reason) - 1] = '\0';
    s_pending = true;
    Serial.printf("[CFG] config mode requested: %s\n", s_reason);
}

void hudPortalEnterIfNeeded() {
    if (!s_pending || s_active) return;
    s_pending = false;
    portalEnterNow();
}

// ==============================================================================
// §124 進入偵測：方向盤鍵長按 N 秒（用家指定「右邊控制鍵向左 5 秒」）
// ------------------------------------------------------------------------------
// 判據點解咁保守：SWC 四格嘅**碼值語義完全未實車證實**（Raw76Codec.h 同一口径），
//   所以呢度只食兩件事：①選定嗰格有冇值（非零／等於指定碼）；②呢個狀態有冇
//   **連續**維持 trig_hold 秒。用家實車觀察後喺 config 頁填實測碼即可收口。
// 安全閘：P 檔＋速 0 先准（行車中唔准斷車況鏈）；一次長按之後一定要**放手**
//   先可以再觸發（防滾輪卡值／連續脈衝反复入 mode）。
// ==============================================================================
static uint32_t s_hold_since_ms = 0;      // 0＝未喺長按中
static bool     s_hold_latched  = false;  // 已觸發過、仲等緊放手
static volatile uint16_t s_hold_permille = 0;
static bool     s_trig_cfg_warned = false;

static uint8_t trigFieldValue(const TeslaCarStatus& car, uint16_t src) {
    switch (src) {
        case 1u:  return car.swcRightButton;
        case 2u:  return car.swcLeftButton;
        case 3u:  return car.hazardRequestCode;
        default:  return car.swcRightScroll;   // 0＝方向盤右滾輪值
    }
}

uint16_t hudPortalHoldPermille() { return s_hold_permille; }

void hudPortalTriggerTick(const TeslaCarStatus& car, uint32_t now_ms) {
    if (s_active || s_pending) {   // 已入咗 mode：倒數同旗標一律清，唔准再畫進度
        s_hold_since_ms = 0;
        s_hold_permille = 0;
        return;
    }

    const uint16_t src  = hudCfg().trig_source;
    const uint16_t code = hudCfg().trig_code;
    const uint8_t  v    = trigFieldValue(car, src);

    // 危險燈做來源時，「任一非零」會俾「泊車開住雙閃」5 秒後自動入 mode ⇒ 拒絕該組合
    //   （要用呢格請喺 config 頁填明確碼，例如 1=BUTTON）。
    if (src == 3u && code == 255u) {
        if (!s_trig_cfg_warned) {
            s_trig_cfg_warned = true;
            portalLog("[CFG] trig disabled: src=3(hazard)+code=255 會俾泊車雙閃誤觸，請填明確碼");
        }
        s_hold_since_ms = 0;
        s_hold_permille = 0;
        return;
    }
    s_trig_cfg_warned = false;

    const bool match = (code == 255u) ? (v != 0u) : (v == (uint8_t)code);
    const bool parked = (car.gear == 'P') && (car.speed <= 0);

    if (!match) {
        if (s_hold_since_ms) {
            portalLog("[CFG] trig aborted: released after %u ms (src=%u v=%u)",
                      (unsigned)(now_ms - s_hold_since_ms), (unsigned)src, (unsigned)v);
        }
        s_hold_since_ms  = 0;
        s_hold_permille  = 0;
        s_hold_latched   = false;      // 放手 ⇒ 允許下一次長按
        return;
    }
    if (!parked) {
        if (!s_hold_latched) {
            portalLog("[CFG] trig gate: gear=%c spd=%d（需 P＋速 0）",
                      car.gear ? car.gear : '?', car.speed);
        }
        s_hold_since_ms = 0;
        s_hold_permille = 0;
        return;
    }

    const uint32_t need_ms = (uint32_t)hudCfg().trig_hold_s * 1000u;
    if (s_hold_latched) return;        // 已觸發、等放手
    if (s_hold_since_ms == 0u) {
        s_hold_since_ms = now_ms;
        portalLog("[CFG] trig hold start: src=%u code=%u v=%u need=%ums",
                  (unsigned)src, (unsigned)code, (unsigned)v, (unsigned)need_ms);
    }
    const uint32_t el = now_ms - s_hold_since_ms;
    s_hold_permille = (need_ms == 0u) ? 1000u
                                      : (uint16_t)((el * 1000u) / need_ms);
    if (s_hold_permille > 1000u) s_hold_permille = 1000u;
    if (el >= need_ms) {
        s_hold_latched  = true;
        s_hold_since_ms = 0;
        s_hold_permille = 0;
        hudPortalRequest("swc_hold");
    }
}

// ==============================================================================
// portal task：handleClient + DNS + 倒數／重啟
// ==============================================================================
static void portalTask(void*) {
    while (true) {
        if (s_dns) s_dns->processNextRequest();
        if (s_server) s_server->handleClient();

        const uint32_t now = portalNowMs();
        if (s_reboot_at_ms && now >= s_reboot_at_ms) {
            portalLog("[CFG] restart now: %s", s_msg);
            esp_restart();   // 返正常模式＝重啟（唯一被證實可靠嘅路徑，見 HudPortal.h）
        }
        if (!s_reboot_at_ms && (now - s_last_http_ms) >= kPortalIdleTimeoutMs) {
            portalScheduleReboot("5 分鐘冇活動 → 返回行車模式", 200);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ==============================================================================
// 只讀 getter（俾 NaviUI 喺 TaskDisplay 畫 QR／PIN／進度）
// ==============================================================================
const char* hudPortalSsid() { return s_ssid; }
const char* hudPortalPin()  { return s_pin; }
bool        hudPortalActive() { return s_active; }
const char* hudPortalMessage() { return s_msg; }
bool        hudPortalOtaRunning() { return s_ota_open; }
uint32_t    hudPortalOtaWritten() { return s_ota_written; }
uint32_t    hudPortalOtaTotal() { return s_ota_total; }
uint8_t     hudPortalStationCount() {
    return s_active ? (uint8_t)WiFi.softAPgetStationNum() : 0;
}
uint32_t    hudPortalRemainingMs() {
    if (!s_active) return 0;
    const uint32_t used = portalNowMs() - s_last_http_ms;
    return (used >= kPortalIdleTimeoutMs) ? 0 : (kPortalIdleTimeoutMs - used);
}

static String portalStatusText() {
    String t = "AP ";
    t += s_ssid;
    t += "｜已連線 ";
    t += String((long)hudPortalStationCount());
    t += " 部｜剩低 ";
    t += String((long)(hudPortalRemainingMs() / 1000u));
    t += " 秒｜";
    t += s_msg;
    return t;
}

// ==============================================================================
// 網頁（PROGMEM）：欄位一律由 /api/config 落 ⇒ 頁面唔抄清單，加設定項只改 HudConfig.cpp
// ⚠ 呢段係 RAW string：結尾 delimiter 必須喺行首，前面唔准有空白。
// ==============================================================================
static const char kPageHtml[] PROGMEM = R"HTMLDOC(<!doctype html>
<html lang="zh-HK"><head><meta charset="utf-8">
<meta name=viewport content="width=device-width,initial-scale=1">
<title>TITA HUD 設定</title>
<style>
body{background:#111417;color:#e8eaed;font:16px/1.5 -apple-system,"PingFang TC",sans-serif;margin:0;padding:16px}
h1{font-size:18px;margin:0 0 4px}h2{font-size:15px;margin:22px 0 8px;color:#8ab4f8}
.st{color:#9aa0a6;font-size:13px;margin-bottom:14px}
.f{display:flex;align-items:center;gap:8px;margin:8px 0;border-bottom:1px solid #262b31;padding-bottom:6px}
.f label{flex:1;font-size:14px}.f small{color:#9aa0a6;display:block;font-size:12px}
input,select{width:104px;background:#1b1f24;color:#e8eaed;border:1px solid #343a41;border-radius:6px;padding:7px}
button{background:#1a73e8;color:#fff;border:0;border-radius:8px;padding:12px 16px;font-size:15px;margin:8px 8px 0 0}
button.g{background:#3c4043}
#msg{margin-top:12px;font-size:14px;color:#f0f4f9;min-height:22px}
.bar{height:8px;background:#262b31;border-radius:4px;overflow:hidden;margin-top:10px}
.bar i{display:block;height:100%;background:#34a853;width:0}
</style></head><body>
<h1>TITA HUD 設定</h1>
<div class=st id=st>載入中…</div>
<h2>設定（儲存後自動重啟套用）</h2>
<div id=form></div>
<button onclick=save()>儲存並重啟</button>
<button class=g onclick=load()>重新讀</button>
<button class=g onclick=exitMode()>即返行車模式</button>
<h2>OTA：經熱點推新 firmware.bin</h2>
<input type=file id=bin accept=".bin">
<button onclick=push()>推送</button>
<div class=bar><i id=bar></i></div>
<div id=msg></div>
<script>
let META=[];
const B64=u=>{let b="";for(let i=0;i<u.length;i+=0x4000)b+=String.fromCharCode.apply(null,u.subarray(i,i+0x4000));return btoa(b)};
const J=(u,o)=>fetch(u,o).then(r=>r.json());
const msg=t=>document.getElementById("msg").textContent=t;
function load(){
 J("/api/config").then(d=>{
  META=d.fields;const f=document.getElementById("form");f.innerHTML="";
  META.forEach(m=>{
   const row=document.createElement("div");row.className="f";
   const lab=document.createElement("label");lab.textContent=m.label;
   const s=document.createElement("small");
   s.textContent=(m.unit?(" "+m.unit+"）"):"")+"（範圍 "+m.min+"–"+m.max+(m.type!=="int"?"，用碼":"")+"）";
   lab.appendChild(s);
   let inp;
   if(m.type==="enum"||m.type==="bool"){
    inp=document.createElement("select");
    const opts=m.type==="enum"?m.opts:["開","關"];
    const vals=m.type==="enum"?opts.map((_,i)=>i):[1,0];
    opts.forEach((o,i)=>{const e=document.createElement("option");e.value=vals[i];e.textContent=o;inp.appendChild(e)});
   }else{inp=document.createElement("input");inp.type="number";inp.min=m.min;inp.max=m.max}
   inp.value=m.v;inp.id="i_"+m.k;row.append(lab,inp);f.appendChild(row)});
  document.getElementById("st").textContent=d.status;
 }).catch(e=>msg("讀設定失敗："+e));
}
function save(){
 const p=META.map(m=>m.k+"="+encodeURIComponent(document.getElementById("i_"+m.k).value)).join("&");
 msg("儲存中…");
 J("/api/config",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:p})
  .then(d=>msg(d.ok?"已儲存，HUD 將於 2 秒後重啟（配置喺 NVS，燒錄／OTA 唔影響）":"失敗："+d.err))
  .catch(e=>msg("儲存失敗："+e));
}
function exitMode(){J("/api/exit",{method:"POST"}).then(()=>msg("重啟中…")).catch(e=>msg("失敗："+e))}
async function push(){
 const file=document.getElementById("bin").files[0];
 if(!file){msg("先揀 firmware.bin");return}
 if(!confirm("推 "+file.name+"（"+(file.size/1024).toFixed(0)+" KB）？完成後 HUD 自動重啟。"))return;
 msg("申請寫入…");
 const st=await J("/api/ota/begin?size="+file.size);
 if(!st.ok){msg("開始失敗："+st.err);return}
 const CH=768;let i=0;
 while(i*CH<file.size){
  const buf=await file.slice(i*CH,(i+1)*CH).arrayBuffer();
  const r=await J("/api/ota/chunk?i="+i,{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:"d="+encodeURIComponent(B64(new Uint8Array(buf)))});
  if(!r.ok){msg("第 "+i+" 塊失敗："+r.err);return}
  document.getElementById("bar").style.width=(100*Math.min(file.size,r.written)/file.size)+"%";
  msg("上傳中 "+(r.written/1024).toFixed(0)+" / "+(file.size/1024).toFixed(0)+" KB");
  i++;
 }
 const en=await J("/api/ota/end",{method:"POST"});
 if(en.ok){document.getElementById("bar").style.width="100%";
  msg("映像已寫入另一條 app 槽（"+(en.written/1024).toFixed(0)+" KB）；HUD 即將重啟，配置唔會受影響。")}
 else msg("映像無效："+en.err+"（舊映像仍然有效）");
}
load();
setInterval(()=>{J("/api/config?act=status").then(d=>{document.getElementById("st").textContent=d.status}).catch(()=>{})},2000);
</script></body></html>)HTMLDOC";

// ==============================================================================
// API handlers
// ==============================================================================
static void handleConfigGet() {
    String out = "{\"fields\":[";
    for (size_t i = 0; i < kCfgFieldCount; i++) {
        const CfgField& f = kCfgFields[i];
        if (i) out += ",";
        out += "{\"k\":\""; out += f.key;
        out += "\",\"label\":\""; out += f.label;
        out += "\",\"unit\":\""; out += f.unit;
        out += "\",\"min\":"; out += String((long)f.min_v);
        out += ",\"max\":";  out += String((long)f.max_v);
        out += ",\"v\":";    out += String((long)hudCfgFieldValue(f));
        out += ",\"type\":\"";
        out += (f.kind == CFG_KIND_ENUM) ? "enum" : (f.kind == CFG_KIND_BOOL ? "bool" : "int");
        out += "\"";
        if (f.kind == CFG_KIND_ENUM && f.opts) {
            out += ",\"opts\":[";
            for (uint8_t o = 0; f.opts[o] != nullptr; o++) {
                if (o) out += ",";
                out += "\""; out += f.opts[o]; out += "\"";
            }
            out += "]";
        }
        out += "}";
    }
    out += "],\"status\":\"";
    out += portalStatusText();
    const esp_partition_t* run = esp_ota_get_running_partition();
    out += "\",\"slot\":\"";
    out += (run && run->label) ? run->label : "?";
    out += "\",\"ver\":\"";
    out += esp_ota_get_app_description()->version;
    out += "\"}";
    s_server->send(200, "application/json", out);
}

static void handleConfigSave() {
    HudConfig* c = hudConfigMutable();
    uint8_t* base = reinterpret_cast<uint8_t*>(c);
    int applied = 0, missing = 0;
    for (size_t i = 0; i < kCfgFieldCount; i++) {
        const CfgField& f = kCfgFields[i];
        if (!s_server->hasArg(f.key)) { missing++; continue; }
        const long v = strtol(s_server->arg(f.key).c_str(), nullptr, 10);
        *reinterpret_cast<uint16_t*>(base + f.offset) =
            (uint16_t)(v < 0 ? 0 : (v > 0xFFFF ? 0xFFFF : v));
        applied++;
    }
    const int fixed = hudConfigClamp(c);
    const bool ok = (applied > 0) && hudConfigSave();
    Jout j;
    j.begin(ok);
    j.num("applied", (uint32_t)applied);
    j.num("missing", (uint32_t)missing);
    j.num("clamped", (uint32_t)fixed);
    j.str("err", ok ? "" : (applied == 0 ? "冇收到任何欄位（唔改任何值）" : "NVS 寫入失敗"));
    j.send();
    portalLog("[CFG] save applied=%d missing=%d clamped=%d nvs=%d",
              applied, missing, fixed, ok ? 1 : 0);
    if (ok) portalScheduleReboot("配置已儲存 → 重啟套用", 2000);
}

// OTA 點解要切塊＋base64：WebServer 收 body 時行 `arg.value = String(plainBuf)`
//   （Parsing.cpp:194），係 C 字串語義 ⇒ 二進位入面一個 0x00 就截断。
//   所以網頁逐塊 base64＋urlencoded，板呢邊 mbedtls_base64_decode 落 s_chunk 再寫 flash。
static void handleOtaBegin() {
    const uint32_t size = (uint32_t)strtoul(s_server->arg("size").c_str(), nullptr, 10);
    Jout j;
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    bool ok = false;
    String err;
    if (!next) {
        err = "分區表冇第二條 app 槽（partitions.csv 要双 app）";
    } else if (size < 100000u || size > next->size) {
        err = "大小不合理：" + String((long)size) + "（槽上限 " + String((long)next->size) + "）";
    } else if (s_ota_open) {
        err = "已經有一次上傳喺進行";
    } else if (!Update.begin(size, U_FLASH)) {
        err = String("Update.begin 失敗：") + Update.errorString();
    } else {
        s_ota_open = true;
        s_ota_total = size;
        s_ota_written = 0;
        s_ota_next_index = 0;
        portalSetMsg("OTA 接收中");
        ok = true;
        portalLog("[OTA] begin size=%u -> slot %s", (unsigned)size, next->label);
    }
    j.begin(ok);
    if (ok && next) j.str("slot", next->label);
    j.num("max", next ? (uint32_t)next->size : 0);
    j.num("written", s_ota_written);
    j.str("err", err);
    j.send();
}

static void handleOtaChunk() {
    Jout j;
    bool ok = false;
    String err;
    if (!s_ota_open) {
        err = "未 begin";
    } else if (!s_server->hasArg("d")) {
        err = "冇 d 欄";
    } else {
        const uint32_t idx = (uint32_t)strtoul(s_server->arg("i").c_str(), nullptr, 10);
        const String b64 = s_server->arg("d");
        size_t decoded = 0;
        if (idx != s_ota_next_index) {
            err = "塊序錯：期望 " + String((long)s_ota_next_index) + "，收到 " + String((long)idx);
        } else if (b64.length() > (size_t)((kPortalOtaChunkBytes + 3) / 3 * 4 + 8)) {
            err = "塊過大";
        } else if (mbedtls_base64_decode(s_chunk, sizeof(s_chunk), &decoded,
                                         (const unsigned char*)b64.c_str(), b64.length()) != 0) {
            err = "base64 解碼失敗";
        } else if (s_ota_written + decoded > s_ota_total) {
            err = "超出宣告大小";
        } else if (Update.write(s_chunk, decoded) != decoded) {
            err = String("flash 寫入失敗：") + Update.errorString();
        } else {
            s_ota_written += decoded;
            s_ota_next_index++;
            ok = true;
            portalLog("[OTA] chunk %u bytes=%u total=%u/%u",
                      (unsigned)idx, (unsigned)decoded, (unsigned)s_ota_written, (unsigned)s_ota_total);
        }
    }
    j.begin(ok);
    j.num("written", s_ota_written);
    j.str("err", err);
    j.send();
    if (!ok) {   // 上傳中途失敗 ⇒ 收返 Update，唔留半開嘅槽俾下一輪撞
        Update.abort();
        s_ota_open = false;
    }
}

static void handleOtaEnd() {
    Jout j;
    bool ok = false;
    String err;
    if (!s_ota_open) {
        err = "未 begin";
    } else {
        s_ota_open = false;
        if (s_ota_written != s_ota_total) {
            err = "少咗成份：" + String((long)s_ota_written) + "/" + String((long)s_ota_total);
            Update.abort();
        } else if (!Update.end(true)) {
            // 魔術字／SHA／空間驗證失敗 ⇒ esp_ota 唔會 set_boot_partition，舊槽照行
            err = String("映像驗證失敗：") + Update.errorString();
            Update.abort();
        } else {
            ok = true;
            portalSetMsg("OTA 完成 → 重啟入新映像");
            portalLog("[OTA] end ok written=%u（配置喺 NVS，不受影響）", (unsigned)s_ota_written);
            portalScheduleReboot("OTA 完成 → 重啟入新映像", 1500);
        }
    }
    j.begin(ok);
    j.num("written", s_ota_written);
    j.str("err", err);
    j.send();
}

static void portalRegisterRoutes() {
    s_server->on("/", HTTP_GET, []() {
        s_last_http_ms = portalNowMs();
        s_server->send_P(200, "text/html; charset=utf-8", kPageHtml);
    });
    s_server->on("/api/config", HTTP_GET, []() {
        s_last_http_ms = portalNowMs();
        if (s_server->arg("act") == "status") {
            Jout j; j.begin(true); j.str("status", portalStatusText());
            j.num("stations", (uint32_t)hudPortalStationCount());
            j.num("remain_s", (uint32_t)(hudPortalRemainingMs() / 1000u));
            j.send();
        } else {
            handleConfigGet();
        }
    });
    s_server->on("/api/config", HTTP_POST, handleConfigSave);
    s_server->on("/api/exit", HTTP_POST, []() {
        s_last_http_ms = portalNowMs();
        Jout j; j.begin(true); j.send();
        portalScheduleReboot("用家手動退出 → 返回行車模式", 800);
    });
    s_server->on("/api/ota/begin", HTTP_GET, handleOtaBegin);
    s_server->on("/api/ota/chunk", HTTP_POST, handleOtaChunk);
    s_server->on("/api/ota/end", HTTP_POST, handleOtaEnd);
    // 呢條唔係擺設：iOS／Android 連上熱點後會探 captive.apple.com／
    //   connectivitycheck.gstatic.com 呢舊 URL，收到 302 先會**自動彈出**頁面。
    //   所以未識嘅路徑一律 302 返本機首頁（順便刷新倒數）。
    s_server->onNotFound([]() {
        s_last_http_ms = portalNowMs();
        const String host = s_server->hostHeader();
        if (host.length() > 0 && host != "192.168.4.1") {
            s_server->sendHeader("Location", String("http://192.168.4.1/"), true);
            s_server->send(302, "text/plain", "redirect");
        } else {
            s_server->send(404, "text/plain", "not found");
        }
    });
    s_server->begin();
}

#endif  // HUD_WIFI_CONFIG
