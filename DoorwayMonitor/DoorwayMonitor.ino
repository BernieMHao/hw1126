#include <atomic>
#include "WiFi.h"
#include "VideoStream.h"
#include "VideoStreamOverlay.h"
#include "StreamIO.h"
#include "RTSP.h"
#include "NNObjectDetection.h"
#include "lwip/sockets.h"

// Enter the credentials for the Wi-Fi network shared by the board and phone.
char wifiName[] = "YOUR_WIFI_NAME";
char wifiPassword[] = "YOUR_WIFI_PASSWORD";

// AMB82 Mini header labels 2 and 1. ECHO must be 3.3 V at the board.
constexpr int TRIG_PIN = 2;
constexpr int ECHO_PIN = 1;
constexpr int NEAR_CM = 100;
constexpr uint32_t SAMPLE_MS = 100;
constexpr uint32_t CAMERA_TRIGGER_MS = 2000;
constexpr uint32_t DEPARTURE_MS = 1000;
constexpr uint32_t CAMERA_FRESH_MS = 1500;
constexpr uint32_t CAMERA_STARTUP_MS = 8000;
constexpr uint8_t PERSON_MISS_FRAMES = 4;
constexpr uint32_t PERSON_HOLD_MS = 600;
constexpr int PERSON_CLASS = 0;
constexpr int MAIN_CAMERA_CHANNEL = 0;
constexpr int DETECTION_CHANNEL = 3;

VideoSetting mainVideo(VIDEO_HD, 15, VIDEO_H264, 0);
VideoSetting detectionVideo(576, 320, 10, VIDEO_RGB, 0);
RTSP videoServer;
StreamIO cameraToVideo(1, 1);
NNObjectDetection detector;
StreamIO cameraToDetector(1, 1);
int httpListener = -1;
int rtspPort = 0;

// Publish the frame timestamp and both flags together from the camera task.
constexpr uint32_t FRAME_RECEIVED = 1;
constexpr uint32_t FRAME_HAS_PERSON = 2;
constexpr uint32_t FRAME_FLAGS = FRAME_RECEIVED | FRAME_HAS_PERSON;
std::atomic<uint32_t> cameraFrame(0);
std::atomic<uint32_t> lastPersonHitAt(0);
uint8_t missedPersonFrames = PERSON_MISS_FRAMES + 1;
std::atomic_flag overlayLock = ATOMIC_FLAG_INIT;
bool personOverlayVisible = false;

int distanceCm = 0;
bool cameraReady = false;
bool personSeen = false;
bool cameraConfigured = false;
bool cameraOn = false;
bool cameraStarted = false;
uint32_t cameraStartedAt = 0;
const char *cameraStatus = "standby";
bool trackingObject = false;
uint32_t objectSince = 0;
uint32_t lastObjectSeen = 0;
bool waiting = false;
uint32_t waitingSince = 0;
uint32_t lastSample = 0;

const char DASHBOARD[] = R"HTML(<!doctype html>
<html lang="zh-Hant">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<link rel="icon" href="data:,">
<title>門口等候看板</title>
<style>
:root { color-scheme: light; font-family: system-ui, sans-serif; background: #eef2f4; color: #142632; }
* { box-sizing: border-box; }
body { margin: 0; }
main { width: min(100% - 32px, 560px); margin: clamp(32px, 12vh, 120px) auto; }
h1 { font-size: 1.25rem; margin: 0 0 16px; }
section { background: #fff; border: 1px solid #dce5e9; border-radius: 20px; overflow: hidden; }
header { background: #e2edf3; padding: 28px 24px; }
header[data-state="waiting"] { background: #ffdfa0; color: #402800; }
header[data-state="checking"] { background: #f5ead6; }
header[data-state="offline"] { background: #f4e4e4; }
h2 { font-size: clamp(1.8rem, 7vw, 2.7rem); margin: 0; }
p { margin: 6px 0 0; line-height: 1.5; }
dl { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 16px; margin: 0; padding: 22px 24px; }
dt { color: #526672; font-size: .9rem; }
dd { margin: 6px 0 0; font-size: 1.35rem; font-weight: 650; font-variant-numeric: tabular-nums; }
@media (max-width: 420px) { dl { grid-template-columns: 1fr 1fr; } }
footer { padding: 16px 24px; border-top: 1px solid #dce5e9; }
#streamAddress { display: block; width: 100%; margin-top: 8px; padding: 8px; font: inherit; color: inherit; background: #fff; border: 1px solid #8299a8; border-radius: 6px; }
#streamAddress[hidden] { display: none; }
</style>
</head>
<body>
<main>
<h1>門口等候看板</h1>
<section aria-label="門口狀態">
<header id="panel" aria-live="polite">
<h2 id="state">正在連線</h2>
<p id="detail">正在讀取門口狀態</p>
</header>
<dl>
<div><dt>超音波距離</dt><dd id="distance">—</dd></div>
<div><dt>人物偵測</dt><dd id="person">—</dd></div>
<div><dt>已等候</dt><dd id="elapsed">—</dd></div>
</dl>
<footer>
<label for="streamAddress" id="streamHelp">正在讀取 RTSP 串流網址</label>
<input id="streamAddress" type="text" readonly hidden>
</footer>
</section>
</main>
<script>
const panel = document.getElementById('panel');
const state = document.getElementById('state');
const detail = document.getElementById('detail');
const distance = document.getElementById('distance');
const person = document.getElementById('person');
const elapsed = document.getElementById('elapsed');
const streamAddress = document.getElementById('streamAddress');
const streamHelp = document.getElementById('streamHelp');

function showStream(port, cameraStatus) {
  const url = port > 0 ? 'rtsp://' + location.hostname + ':' + port : '';
  let help = '串流網址暫時無法取得';
  if (url) help = '將串流網址貼到 VLC 的「開啟網路串流」';
  else if (cameraStatus === 'standby') help = '相機啟動後顯示串流網址';
  streamAddress.hidden = !(port > 0);
  if (streamAddress.value !== url) streamAddress.value = url;
  if (streamHelp.textContent !== help) streamHelp.textContent = help;
}

function showStatus(mode, label, description) {
  if (panel.dataset.state !== mode) panel.dataset.state = mode;
  if (state.textContent !== label) state.textContent = label;
  if (detail.textContent !== description) detail.textContent = description;
}

async function refresh() {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 2000);
  try {
    const response = await fetch('/status', { cache: 'no-store', signal: controller.signal });
    if (!response.ok) throw new Error('Status unavailable');
    const data = await response.json();
    showStream(data.rtspPort, data.cameraStatus);
    distance.textContent = data.distanceCm === null ? '無回波' : data.distanceCm + ' cm';
    person.textContent = data.cameraReady ? (data.personSeen ? '偵測到人' : '未偵測到') : '—';
    elapsed.textContent = data.waiting ? data.waitSeconds + ' 秒' : '—';
    if (data.cameraStatus === 'standby') {
      if (data.checking) {
        showStatus('checking', '偵測到物體', '持續停留 2 秒後開啟相機');
      } else {
        showStatus('clear', '相機待機', data.nearCm + ' 公分內有物體停留才會啟動');
      }
    } else if (!data.cameraReady) {
      if (data.cameraStatus === 'starting') {
        showStatus('checking', '相機啟動中', '正在等待第一筆人物偵測結果');
      } else {
        showStatus('offline', '相機未就緒', '尚未收到偵測結果，請查看 Arduino 序列監控');
      }
    } else if (data.waiting) {
      showStatus('waiting', '有人等候', '已確認門口有人停留');
    } else if (data.distanceCm === null) {
      showStatus('checking', '未收到回波', '超音波目前沒有量到距離');
    } else {
      showStatus('clear', '無人等候', '等候範圍 ' + data.nearCm + ' 公分');
    }
  } catch {
    showStream(0);
    showStatus('offline', '連線中斷', '請確認手機與板子在同一個 Wi-Fi');
    distance.textContent = '—';
    person.textContent = '—';
    elapsed.textContent = '—';
  } finally {
    clearTimeout(timeout);
    setTimeout(refresh, 500);
  }
}

refresh();
</script>
</body>
</html>)HTML";

void updatePersonOverlay(std::vector<ObjectDetectionResult> &results, bool detected)
{
    OSD.createBitmap(MAIN_CAMERA_CHANNEL);
    if (detected) {
        const int width = mainVideo.width();
        const int height = mainVideo.height();
        for (auto &result : results) {
            if (result.type() != PERSON_CLASS) {
                continue;
            }
            const int left = constrain(static_cast<int>(result.xMin() * width), 0, width - 1);
            const int right = constrain(static_cast<int>(result.xMax() * width), 0, width - 1);
            const int top = constrain(static_cast<int>(result.yMin() * height), 0, height - 1);
            const int bottom = constrain(static_cast<int>(result.yMax() * height), 0, height - 1);
            if (right <= left || bottom <= top) {
                continue;
            }
            OSD.drawRect(MAIN_CAMERA_CHANNEL, left, top, right, bottom, 3, OSD_COLOR_GREEN);
            char label[20];
            snprintf(label, sizeof(label), "Person %d%%", result.score());
            const int textWidth = OSD.getTextWidth(MAIN_CAMERA_CHANNEL) * static_cast<int>(strlen(label));
            const int textHeight = OSD.getTextHeight(MAIN_CAMERA_CHANNEL);
            const int maxLabelX = constrain(width - textWidth, 0, width - 1);
            const int labelX = constrain(left, 0, maxLabelX);
            const int labelY = constrain(top - textHeight, 0, height - textHeight);
            OSD.drawText(MAIN_CAMERA_CHANNEL, labelX, labelY, label, OSD_COLOR_GREEN);
        }
    }
    OSD.update(MAIN_CAMERA_CHANNEL);
    personOverlayVisible = detected;
}

bool hasRecentPerson(uint32_t frame)
{
    const uint32_t hitAt = lastPersonHitAt.load(std::memory_order_relaxed);
    return (frame & FRAME_HAS_PERSON) && millis() - hitAt < PERSON_HOLD_MS;
}

void publishCameraFrame(std::vector<ObjectDetectionResult> results)
{
    const uint32_t now = millis();
    bool detected = false;
    for (auto &result : results) {
        if (result.type() == PERSON_CLASS) {
            detected = true;
            break;
        }
    }
    if (detected) {
        lastPersonHitAt.store(now, std::memory_order_relaxed);
        missedPersonFrames = 0;
    } else if (missedPersonFrames <= PERSON_MISS_FRAMES) {
        ++missedPersonFrames;
    }
    const bool holdingPerson = missedPersonFrames <= PERSON_MISS_FRAMES &&
        now - lastPersonHitAt.load(std::memory_order_relaxed) < PERSON_HOLD_MS;
    const uint32_t frame = (now & ~FRAME_FLAGS) | FRAME_RECEIVED |
        (holdingPerson ? FRAME_HAS_PERSON : 0);
    cameraFrame.store(frame, std::memory_order_release);

    // Keep the last rendered boxes through short gaps in detection.
    if (rtspPort > 0 && (detected || !holdingPerson) &&
        !overlayLock.test_and_set(std::memory_order_acquire)) {
        if (detected || personOverlayVisible) {
            updatePersonOverlay(results, detected);
        }
        overlayLock.clear(std::memory_order_release);
    }
}

int measureDistanceCm()
{
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);
    const uint32_t echoUs = pulseIn(ECHO_PIN, HIGH, 25000);
    return echoUs == 0 ? 0 : (echoUs * 343UL + 10000) / 20000;
}

void sampleDoorway()
{
    distanceCm = measureDistanceCm();
    const uint32_t sampledAt = millis();
    const bool objectNear = distanceCm >= 2 && distanceCm <= NEAR_CM;
    if (objectNear) {
        lastObjectSeen = sampledAt;
        if (!trackingObject) {
            trackingObject = true;
            objectSince = sampledAt;
        }
    } else {
        trackingObject = false;
    }

    if (!cameraOn && trackingObject && sampledAt - objectSince >= CAMERA_TRIGGER_MS) {
        startCamera();
        lastObjectSeen = millis();
    } else if (cameraOn && !objectNear && sampledAt - lastObjectSeen >= DEPARTURE_MS) {
        stopCamera();
    }
    if (!cameraOn) {
        return;
    }

    const uint32_t frame = cameraFrame.load(std::memory_order_acquire);
    const uint32_t now = millis();
    cameraReady = (frame & FRAME_RECEIVED) && now - (frame & ~FRAME_FLAGS) < CAMERA_FRESH_MS;
    const char *status = "error";
    if (cameraReady) {
        status = "ready";
    } else if (cameraStarted && !(frame & FRAME_RECEIVED) && now - cameraStartedAt < CAMERA_STARTUP_MS) {
        status = "starting";
    }
    if (strcmp(cameraStatus, status) != 0) {
        cameraStatus = status;
        Serial.print("[Camera] ");
        Serial.println(cameraReady ? "Inference running" : "No recent inference results");
    }
    personSeen = cameraReady && hasRecentPerson(frame);
    // Expire the overlay even if inference stops delivering frames altogether.
    if (!personSeen && rtspPort > 0 && !overlayLock.test_and_set(std::memory_order_acquire)) {
        const uint32_t latestFrame = cameraFrame.load(std::memory_order_acquire);
        if (personOverlayVisible && !hasRecentPerson(latestFrame)) {
            OSD.createBitmap(MAIN_CAMERA_CHANNEL);
            OSD.update(MAIN_CAMERA_CHANNEL);
            personOverlayVisible = false;
        }
        overlayLock.clear(std::memory_order_release);
    }
    if (personSeen && objectNear) {
        if (!waiting) {
            waiting = true;
            waitingSince = now;
        }
    } else if (!personSeen) {
        waiting = false;
    }
}

bool sendBytes(int client, const char *data, size_t length)
{
    const uint32_t started = millis();
    while (length > 0 && millis() - started < 220) {
        const int sent = lwip_send(client, data, length, MSG_DONTWAIT);
        if (sent > 0) {
            data += sent;
            length -= sent;
        } else if (sent < 0 && errno == EWOULDBLOCK) {
            delay(1);
        } else {
            break;
        }
    }
    return length == 0;
}

void sendResponse(int client, const char *status, const char *type, const char *body)
{
    char header[160];
    const size_t length = strlen(body);
    snprintf(header, sizeof(header),
             "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
             "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
             status, type, (unsigned)length);
    if (sendBytes(client, header, strlen(header))) {
        sendBytes(client, body, length);
    }
}

void serveDashboard()
{
    if (httpListener < 0) {
        return;
    }
    const int client = lwip_accept(httpListener, nullptr, nullptr);
    if (client < 0) {
        return;
    }

    char request[96] = {};
    size_t requestLength = 0;
    size_t headerBytes = 0;
    bool requestLineComplete = false;
    bool headerLineEmpty = true;
    bool headersComplete = false;
    const uint32_t started = millis();

    while (millis() - started < 220 && headerBytes < 4096) {
        char byte;
        const int received = lwip_recv(client, &byte, sizeof(byte), MSG_DONTWAIT);
        if (received < 0 && errno == EWOULDBLOCK) {
            delay(1);
            continue;
        }
        if (received <= 0) {
            break;
        }
        ++headerBytes;
        if (byte == '\r') {
            continue;
        }
        if (!requestLineComplete) {
            if (byte == '\n') {
                requestLineComplete = true;
            } else if (requestLength == sizeof(request) - 1) {
                break;
            } else {
                request[requestLength++] = byte;
            }
        } else if (byte == '\n') {
            if (headerLineEmpty) {
                headersComplete = true;
                break;
            }
            headerLineEmpty = true;
        } else {
            headerLineEmpty = false;
        }
    }

    if (headersComplete) {
        if (strncmp(request, "GET / HTTP/1.", 13) == 0) {
            sendResponse(client, "200 OK", "text/html; charset=utf-8", DASHBOARD);
        } else if (strncmp(request, "GET /status HTTP/1.", 19) == 0) {
            char distance[12] = "null";
            if (distanceCm > 0) {
                snprintf(distance, sizeof(distance), "%d", distanceCm);
            }
            char json[192];
            snprintf(json, sizeof(json),
                     "{\"distanceCm\":%s,\"nearCm\":%d,\"cameraReady\":%s,"
                     "\"cameraStatus\":\"%s\",\"checking\":%s,\"waiting\":%s,\"waitSeconds\":%lu,"
                     "\"rtspPort\":%d,\"personSeen\":%s}",
                     distance, NEAR_CM, cameraReady ? "true" : "false", cameraStatus,
                     trackingObject && !cameraOn ? "true" : "false", waiting ? "true" : "false",
                     waiting ? (unsigned long)((millis() - waitingSince) / 1000) : 0UL,
                     rtspPort, personSeen ? "true" : "false");
            sendResponse(client, "200 OK", "application/json", json);
        } else {
            sendResponse(client, "404 Not Found", "text/plain", "");
        }
    }
    lwip_close(client);
}

int startDashboard()
{
    const int listener = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0) {
        return -1;
    }

    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(80);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (lwip_bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0 ||
        lwip_listen(listener, 2) < 0 ||
        lwip_fcntl(listener, F_SETFL, O_NONBLOCK) < 0) {
        lwip_close(listener);
        return -1;
    }
    return listener;
}

void startCamera()
{
    cameraOn = true;
    cameraStatus = "starting";
    Serial.println("[Camera] Starting the primary and RGB channels");
    if (!cameraConfigured) {
        mainVideo.setBitrate(1200 * 1024);
        Camera.configVideoChannel(MAIN_CAMERA_CHANNEL, mainVideo);
        Camera.configVideoChannel(DETECTION_CHANNEL, detectionVideo);
    }
    Camera.videoInit();

    if (!cameraConfigured) {
        videoServer.configVideo(mainVideo);
        detector.configVideo(detectionVideo);
        detector.modelSelect(OBJECT_DETECTION, DEFAULT_YOLOV4TINY, NA_MODEL, NA_MODEL);
        detector.setResultCallback(publishCameraFrame);
        detector.begin();
        cameraToDetector.setStackSize();
        cameraToDetector.setTaskPriority();
        cameraConfigured = true;
    }
    videoServer.begin();

    cameraToVideo.registerInput(Camera.getStream(MAIN_CAMERA_CHANNEL));
    cameraToVideo.registerOutput(videoServer);
    if (cameraToVideo.begin() == 0) {
        rtspPort = videoServer.getPort();
    } else {
        Serial.println("[RTSP] Could not start the video stream");
    }
    Camera.channelBegin(MAIN_CAMERA_CHANNEL);
    if (rtspPort > 0) {
        OSD.configVideo(MAIN_CAMERA_CHANNEL, mainVideo);
        OSD.begin();
        Serial.print("RTSP: rtsp://");
        Serial.print(WiFi.localIP());
        Serial.print(":");
        Serial.println(rtspPort);
    }
    cameraToDetector.registerInput(Camera.getStream(DETECTION_CHANNEL));
    cameraToDetector.registerOutput(detector);
    if (cameraToDetector.begin() == 0) {
        Camera.channelBegin(DETECTION_CHANNEL);
        cameraStartedAt = millis();
        cameraStarted = true;
        Serial.println("[Camera] Waiting for inference results");
    } else {
        Serial.println("[Camera] Could not initialize the camera or detection stream");
    }
}

void stopCamera()
{
    // Wait for the inference callback to finish before removing the overlay.
    if (cameraStarted) {
        cameraToDetector.end();
        Camera.channelEnd(DETECTION_CHANNEL);
    }
    if (rtspPort > 0) {
        cameraToVideo.end();
        OSD.end();
    }
    videoServer.end();
    Camera.channelEnd(MAIN_CAMERA_CHANNEL);
    Camera.videoDeinit();
    rtspPort = 0;
    cameraFrame.store(0, std::memory_order_relaxed);
    lastPersonHitAt.store(0, std::memory_order_relaxed);
    missedPersonFrames = PERSON_MISS_FRAMES + 1;
    personOverlayVisible = false;
    cameraReady = false;
    personSeen = false;
    cameraStarted = false;
    cameraOn = false;
    cameraStatus = "standby";
    waiting = false;
    Serial.println("[Camera] Standby");
}

void setup()
{
    Serial.begin(115200);
    pinMode(TRIG_PIN, OUTPUT);
    digitalWrite(TRIG_PIN, LOW);
    pinMode(ECHO_PIN, INPUT);

    while (WiFi.begin(wifiName, wifiPassword) != WL_CONNECTED) {
        Serial.println("Waiting for Wi-Fi. Check wifiName and wifiPassword.");
        delay(2000);
    }

    httpListener = startDashboard();
    if (httpListener < 0) {
        Serial.println("Could not start the dashboard on port 80.");
        return;
    }
    Serial.print("Dashboard: http://");
    Serial.println(WiFi.localIP());
}

void loop()
{
    const uint32_t now = millis();
    if (now - lastSample >= SAMPLE_MS) {
        lastSample = now;
        sampleDoorway();
    }
    serveDashboard();
    delay(5);
}
