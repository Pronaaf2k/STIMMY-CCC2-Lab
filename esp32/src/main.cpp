#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <esp_system.h>
#include <stdarg.h>
#include "../../stimmy_protocol.h"
#include "stimmy_web.h"

namespace {
constexpr char AP_NAME[] = "STIMMY-LAB";
constexpr char AP_PASSWORD[] = "stimmy2026";
constexpr int RX_PIN = 16, TX_PIN = 17;
constexpr uint32_t LINK_TIMEOUT_MS = 1800, COMMAND_TIMEOUT_MS = 2200;
constexpr uint32_t OLED_TIMEOUT_MS = 4500;
constexpr size_t HISTORY_SIZE = 240, EVENT_SIZE = 80;
WebServer server(80);

struct Sample {
    uint32_t time;
    int16_t a, b, temperature, humidity;
};
struct Event {
    uint32_t id, time;
    const char *kind;
    char zone;
    char message[76];
};
struct PendingCommand {
    int32_t id;
    bool active;
    const char *status;
    char line[STIMMY_LINE_SIZE];
    size_t length;
    uint32_t started, lastSend;
};
struct MotionTracker {
    int candidate, stable;
    uint8_t samples;
};
struct OledFrame {
    uint8_t staging[STIMMY_OLED_BYTES], pixels[STIMMY_OLED_BYTES];
    unsigned nextPage;
    bool stagingPresent, present, complete;
    uint32_t updated;
};

int32_t values[F_TOTAL] = {};
bool hasFrame = false, linkOnline = false;
uint32_t lastFrame, lastSample, eventId;
int32_t nextCommandId;
int32_t lastProbeTest;
Sample history[HISTORY_SIZE];
Event events[EVENT_SIZE];
size_t historyHead, historyCount, eventHead, eventCount;
PendingCommand pending = {0, false, "idle", {}, 0, 0, 0};
MotionTracker motions[2] = {};
OledFrame screens[2] = {};

bool online() { return hasFrame && millis() - lastFrame <= LINK_TIMEOUT_MS; }
bool zoneAlarm(const int32_t *frame, unsigned base) {
    return frame[base] && frame[base + 3] && frame[base + 4];
}

void logEvent(const char *kind, char zone, const char *format, ...) {
    Event &event = events[eventHead];
    event.id = ++eventId;
    event.time = millis() / 1000U;
    event.kind = kind;
    event.zone = zone;
    va_list args;
    va_start(args, format);
    vsnprintf(event.message, sizeof(event.message), format, args);
    va_end(args);
    eventHead = (eventHead + 1U) % EVENT_SIZE;
    if (eventCount < EVENT_SIZE) ++eventCount;
}

bool validFrame(const int32_t *frame) {
    if (frame[F_SEQ] <= 0 || frame[F_UPTIME] < 0 || frame[F_ENTRIES] < 0 ||
        frame[F_EXITS] < 0 || frame[F_ACK_ID] < 0) return false;
    const unsigned flags[] = {F_CLIMATE,F_A_VALID,F_A_ARMED,F_A_NEAR,F_A_MOTION,
        F_B_VALID,F_B_ARMED,F_B_NEAR,F_B_MOTION,F_ALARM,F_COUNT_MODE,F_ACK_STATUS,F_CLIMATE_ARMED,F_CLIMATE_ALARM,
        F_TEMP_ALARM,F_HUM_ALARM};
    for (unsigned flag : flags) if (frame[flag] < 0 || frame[flag] > 1) return false;
    if (frame[F_TEMP] < 0 || frame[F_TEMP] > 60 || frame[F_HUM] < 0 || frame[F_HUM] > 100) return false;
    for (unsigned base : {unsigned(F_A_VALID), unsigned(F_B_VALID)}) {
        if (frame[base + 2] < 5 || frame[base + 2] > 200) return false;
        if (frame[base] && (frame[base + 1] < 2 || frame[base + 1] > 400)) return false;
        if (frame[base + 6] < -8000 || frame[base + 6] > 8000) return false;
    }
    if (frame[F_PROFILE] < PROFILE_CUSTOM || frame[F_PROFILE] >= PROFILE_TOTAL ||
        frame[F_TEMP_LIMIT] < 10 || frame[F_TEMP_LIMIT] > 60 || frame[F_HUM_LIMIT] < 20 || frame[F_HUM_LIMIT] > 100) return false;
    for (unsigned base : {unsigned(F_A_HITS), unsigned(F_B_HITS)}) {
        if (frame[base] < 0 || frame[base+1] < 0 || frame[base+1] > 400 || frame[base+2] < 0) return false;
    }
    if (frame[F_CLIMATE_ALARM] != (frame[F_TEMP_ALARM] || frame[F_HUM_ALARM]) ||
        frame[F_ALERT_SEQUENCE] < 0 || frame[F_ALERT_CAUSES] < 0 || frame[F_ALERT_CAUSES] > 15 ||
        frame[F_TEST_ID] < 0 || frame[F_TEST_STATUS] < TEST_IDLE || frame[F_TEST_STATUS] > TEST_STOPPED ||
        frame[F_TEST_SECONDS] < 0 || frame[F_TEST_SECONDS] > int32_t(STIMMY_TEST_SECONDS) ||
        (frame[F_TEST_STATUS] == TEST_RUNNING) != (frame[F_TEST_SECONDS] > 0) ||
        frame[F_TEST_CHECKS] < 0 || frame[F_TEST_CHECKS] > 255) return false;
    return bool(frame[F_ALARM]) == (zoneAlarm(frame, F_A_VALID) || zoneAlarm(frame, F_B_VALID) || frame[F_CLIMATE_ALARM]);
}

void trackMotion(const int32_t *frame, unsigned base, unsigned zone) {
    MotionTracker &motion = motions[zone];
    int speed = frame[base + 5] ? frame[base + 6] : 0;
    int direction = speed < -15 ? -1 : speed > 15 ? 1 : 0;
    if (direction != motion.candidate) { motion.candidate = direction; motion.samples = 1; }
    else if (motion.samples < 3) ++motion.samples;
    if (motion.samples < 2 || motion.stable == direction) return;
    motion.stable = direction;
    if (direction) logEvent("motion", char('A' + zone), "%s at %ld cm/s",
                            direction < 0 ? "Approaching" : "Moving away", labs(speed));
    else logEvent("motion", char('A' + zone), "Movement ended");
}

void acceptFrame(const int32_t *frame) {
    bool restarted = hasFrame && frame[F_UPTIME] < values[F_UPTIME];
    if (!linkOnline || restarted) {
        logEvent("system", '-', restarted ? "STM32 restarted" : "STM32 serial link connected");
        linkOnline = true;
        memset(motions, 0, sizeof(motions));
        if (restarted) lastProbeTest = 0;
    }
    for (unsigned zone = 0; zone < 2; ++zone) {
        unsigned base = zone == 0 ? F_A_VALID : F_B_VALID;
        char name = char('A' + zone);
        bool before = hasFrame && !restarted && zoneAlarm(values, base);
        bool after = zoneAlarm(frame, base);
        if (after != before) logEvent(after ? "alarm" : "clear", name,
                                      after ? "Proximity alarm triggered" : "Proximity alarm cleared");
        if (hasFrame && !restarted && frame[base + 2] != values[base + 2])
            logEvent("control", name, "Threshold set to %ld cm", long(frame[base + 2]));
        if (hasFrame && !restarted && frame[base + 3] != values[base + 3])
            logEvent("control", name, frame[base + 3] ? "Zone armed" : "Zone disarmed");
        trackMotion(frame, base, zone);
    }
    if (hasFrame && !restarted) {
        if (frame[F_PROFILE] != values[F_PROFILE]) logEvent("control", '-', "Monitoring profile changed");
        if (frame[F_TEMP_ALARM] != values[F_TEMP_ALARM])
            logEvent(frame[F_TEMP_ALARM] ? "alarm" : "clear", '-', frame[F_TEMP_ALARM] ? "Temperature limit reached" : "Temperature alert cleared");
        if (frame[F_HUM_ALARM] != values[F_HUM_ALARM])
            logEvent(frame[F_HUM_ALARM] ? "alarm" : "clear", '-', frame[F_HUM_ALARM] ? "Humidity limit reached" : "Humidity alert cleared");
        if (frame[F_CLIMATE_ARMED] != values[F_CLIMATE_ARMED]) logEvent("control", '-', frame[F_CLIMATE_ARMED] ? "Climate alerts enabled" : "Climate alerts disabled");
        if (frame[F_A_HITS] < values[F_A_HITS] || frame[F_B_HITS] < values[F_B_HITS]) logEvent("control", '-', "Session statistics reset");
        if (frame[F_COUNT_MODE] != values[F_COUNT_MODE])
            logEvent("control", '-', frame[F_COUNT_MODE] ? "Doorway counting enabled" : "Doorway counting paused");
        if (frame[F_ENTRIES] > values[F_ENTRIES]) logEvent("entry", '-', "Entry A to B (%ld total)", long(frame[F_ENTRIES]));
        if (frame[F_EXITS] > values[F_EXITS]) logEvent("exit", '-', "Exit B to A (%ld total)", long(frame[F_EXITS]));
        if (frame[F_ENTRIES] < values[F_ENTRIES] || frame[F_EXITS] < values[F_EXITS])
            logEvent("control", '-', "Passage counters reset");
    }
    if (!hasFrame || restarted || frame[F_TEST_ID] != values[F_TEST_ID] || frame[F_TEST_STATUS] != values[F_TEST_STATUS]) {
        if (frame[F_TEST_STATUS] == TEST_RUNNING) logEvent("test", '-', "System self-test started (simulated alarms)");
        else if (frame[F_TEST_STATUS] == TEST_COMPLETE) logEvent("test", '-', "System self-test finished; review results");
        else if (frame[F_TEST_STATUS] == TEST_STOPPED) logEvent("test", '-', "System self-test stopped");
    }
    memcpy(values, frame, sizeof(values));
    lastFrame = millis();
    hasFrame = true;
    if (pending.active && values[F_ACK_ID] == pending.id) {
        pending.active = false;
        pending.status = values[F_ACK_STATUS] ? "applied" : "rejected";
    }
}

void acceptOled(const char *line) {
    unsigned index, page;
    bool present;
    uint8_t pixels[STIMMY_OLED_WIDTH];
    if (!stimmy_decode_oled(line, &index, &page, &present, pixels)) return;
    OledFrame &screen = screens[index];
    if (page == 0) { screen.nextPage = 0; screen.stagingPresent = present; }
    if (screen.nextPage != page || screen.stagingPresent != present) {
        screen.nextPage = STIMMY_OLED_PAGES;
        return;
    }
    memcpy(screen.staging + page * STIMMY_OLED_WIDTH, pixels, sizeof(pixels));
    if (++screen.nextPage == STIMMY_OLED_PAGES) {
        memcpy(screen.pixels, screen.staging, sizeof(screen.pixels));
        screen.present = screen.stagingPresent;
        screen.complete = true;
        screen.updated = millis();
    }
}

void receiveSerial() {
    static char line[STIMMY_LINE_SIZE];
    static size_t length;
    while (Serial2.available()) {
        char byte = char(Serial2.read());
        if (byte == '@') { line[0] = byte; length = 1; }
        else if (byte == '\n' && length) {
            line[length] = '\0';
            if (line[1] == 'O') acceptOled(line);
            else {
                int32_t frame[F_TOTAL];
                if (stimmy_decode(line, 'T', frame, F_TOTAL) && validFrame(frame)) acceptFrame(frame);
            }
            length = 0;
        } else if (byte != '\r' && length) {
            if (length < sizeof(line) - 1U) line[length++] = byte;
            else length = 0;
        }
    }
}

bool queueCommand(int32_t kind, int32_t index, int32_t value) {
    if (pending.active) return false;
    nextCommandId = nextCommandId == INT32_MAX ? 1 : nextCommandId + 1;
    int32_t command[C_TOTAL] = {nextCommandId, kind, index, value};
    size_t length = stimmy_encode(pending.line, sizeof(pending.line), 'C', command, C_TOTAL);
    if (!length) return false;
    pending.id = nextCommandId;
    pending.length = length;
    pending.active = true;
    pending.status = "waiting";
    pending.started = pending.lastSend = millis();
    Serial2.write(reinterpret_cast<const uint8_t *>(pending.line), length);
    return true;
}

void maintainSession() {
    uint32_t now = millis();
    if (linkOnline && !online()) {
        linkOnline = false;
        logEvent("system", '-', "STM32 serial link lost");
    }
    if (hasFrame && now - lastSample >= 1000U) {
        lastSample = now;
        bool live = online();
        history[historyHead] = {now / 1000U,
            int16_t(live && values[F_A_VALID] ? values[F_A_DISTANCE] : -1),
            int16_t(live && values[F_B_VALID] ? values[F_B_DISTANCE] : -1),
            int16_t(live && values[F_CLIMATE] ? values[F_TEMP] : -1),
            int16_t(live && values[F_CLIMATE] ? values[F_HUM] : -1)};
        historyHead = (historyHead + 1U) % HISTORY_SIZE;
        if (historyCount < HISTORY_SIZE) ++historyCount;
    }
    if (pending.active) {
        if (now - pending.started >= COMMAND_TIMEOUT_MS) {
            pending.active = false;
            pending.status = "timeout";
            logEvent("system", '-', "Control command timed out");
        } else if (now - pending.lastSend >= 300U) {
            Serial2.write(reinterpret_cast<const uint8_t *>(pending.line), pending.length);
            pending.lastSend = now;
        }
    }
    if (online() && !pending.active && values[F_TEST_STATUS] == TEST_RUNNING &&
        !(values[F_TEST_CHECKS] & CHECK_UART_RX) && lastProbeTest != values[F_TEST_ID]) {
        if (queueCommand(CMD_TEST_PROBE, -1, values[F_TEST_ID])) lastProbeTest = values[F_TEST_ID];
    }
}

void appendBool(String &out, bool value) { out += value ? "true" : "false"; }
void appendReading(String &out, int value, bool valid) {
    if (valid) out += value;
    else out += "null";
}
void appendQuoted(String &out, const char *value) {
    out += '"';
    while (*value) {
        if (*value == '"' || *value == '\\') out += '\\';
        if (uint8_t(*value) >= 32U) out += *value;
        ++value;
    }
    out += '"';
}

void sendJson(int status, const String &body) {
    server.sendHeader("Cache-Control", "no-store");
    server.send(status, "application/json", body);
}

void handleState() {
    bool live = online();
    String out; out.reserve(1400);
    out += "{\"online\":"; appendBool(out, live);
    out += ",\"ageMs\":"; if (hasFrame) out += millis() - lastFrame; else out += "null";
    out += ",\"uptime\":"; appendReading(out, values[F_UPTIME], hasFrame);
    out += ",\"climate\":{\"temperature\":"; appendReading(out, values[F_TEMP], live && values[F_CLIMATE]);
    out += ",\"humidity\":"; appendReading(out, values[F_HUM], live && values[F_CLIMATE]);
    out += ",\"armed\":"; appendBool(out, values[F_CLIMATE_ARMED]);
    out += ",\"alarm\":"; appendBool(out, live && values[F_CLIMATE_ALARM]);
    out += ",\"tempAlarm\":"; appendBool(out, live && values[F_TEMP_ALARM]);
    out += ",\"humAlarm\":"; appendBool(out, live && values[F_HUM_ALARM]);
    out += ",\"tempLimit\":"; appendReading(out, values[F_TEMP_LIMIT], hasFrame);
    out += ",\"humLimit\":"; appendReading(out, values[F_HUM_LIMIT], hasFrame);
    out += ",\"tempMin\":"; appendReading(out, values[F_TEMP_MIN], hasFrame && values[F_TEMP_MIN] >= 0);
    out += ",\"tempMax\":"; appendReading(out, values[F_TEMP_MAX], hasFrame && values[F_TEMP_MAX] >= 0);
    out += ",\"humMin\":"; appendReading(out, values[F_HUM_MIN], hasFrame && values[F_HUM_MIN] >= 0);
    out += ",\"humMax\":"; appendReading(out, values[F_HUM_MAX], hasFrame && values[F_HUM_MAX] >= 0);
    out += "},\"zones\":[";
    for (unsigned zone = 0; zone < 2; ++zone) {
        if (zone) out += ',';
        unsigned base = zone == 0 ? F_A_VALID : F_B_VALID;
        out += "{\"distance\":"; appendReading(out, values[base + 1], live && values[base]);
        out += ",\"threshold\":"; appendReading(out, values[base + 2], hasFrame);
        out += ",\"armed\":"; appendBool(out, values[base + 3]);
        out += ",\"near\":"; appendBool(out, live && values[base] && values[base + 4]);
        out += ",\"alarm\":"; appendBool(out, live && zoneAlarm(values, base));
        out += ",\"speed\":"; appendReading(out, values[base + 6], live && values[base + 5]);
        unsigned stats = zone == 0 ? F_A_HITS : F_B_HITS;
        out += ",\"hits\":"; appendReading(out, values[stats], hasFrame);
        out += ",\"minimum\":"; appendReading(out, values[stats+1], hasFrame && values[stats+1] > 0);
        out += ",\"nearSeconds\":"; appendReading(out, values[stats+2], hasFrame);
        out += '}';
    }
    out += "],\"alarm\":"; appendBool(out, live && values[F_ALARM]);
    out += ",\"alertEvent\":{\"id\":"; appendReading(out, values[F_ALERT_SEQUENCE], hasFrame);
    out += ",\"causes\":"; appendReading(out, values[F_ALERT_CAUSES], hasFrame); out += '}';
    out += ",\"test\":{\"id\":"; appendReading(out, values[F_TEST_ID], hasFrame);
    out += ",\"status\":"; appendReading(out, values[F_TEST_STATUS], live);
    out += ",\"seconds\":"; appendReading(out, values[F_TEST_SECONDS], live);
    out += ",\"checks\":"; appendReading(out, values[F_TEST_CHECKS], hasFrame); out += '}';
    out += ",\"profile\":"; appendReading(out, values[F_PROFILE], hasFrame);
    out += ",\"countMode\":"; appendBool(out, values[F_COUNT_MODE]);
    out += ",\"entries\":"; appendReading(out, values[F_ENTRIES], hasFrame);
    out += ",\"exits\":"; appendReading(out, values[F_EXITS], hasFrame);
    out += ",\"command\":{\"id\":"; out += pending.id;
    out += ",\"status\":"; appendQuoted(out, pending.status);
    out += "}}";
    sendJson(200, out);
}

void handleHistory() {
    String out; out.reserve(historyCount * 46U + eventCount * 130U + 64U);
    out += "{\"samples\":[";
    for (size_t i = 0; i < historyCount; ++i) {
        if (i) out += ',';
        const Sample &sample = history[(historyHead + HISTORY_SIZE - historyCount + i) % HISTORY_SIZE];
        out += '['; out += sample.time;
        for (int16_t reading : {sample.a, sample.b, sample.temperature, sample.humidity}) {
            out += ','; appendReading(out, reading, reading >= 0);
        }
        out += ']';
    }
    out += "],\"events\":[";
    for (size_t i = 0; i < eventCount; ++i) {
        if (i) out += ',';
        const Event &event = events[(eventHead + EVENT_SIZE - 1U - i) % EVENT_SIZE];
        out += "{\"id\":"; out += event.id;
        out += ",\"time\":"; out += event.time;
        out += ",\"kind\":"; appendQuoted(out, event.kind);
        out += ",\"zone\":\""; out += event.zone; out += '"';
        out += ",\"message\":"; appendQuoted(out, event.message); out += '}';
    }
    out += "]}";
    sendJson(200, out);
}

void handleOled() {
    String out; out.reserve(4400);
    out += "{\"screens\":[";
    for (unsigned i = 0; i < 2; ++i) {
        if (i) out += ',';
        const OledFrame &screen = screens[i];
        if (!online() || !screen.complete || millis() - screen.updated > OLED_TIMEOUT_MS) {
            out += "null";
            continue;
        }
        out += "{\"present\":"; appendBool(out, screen.present);
        out += ",\"pixels\":\"";
        for (uint8_t byte : screen.pixels) {
            out += stimmy_hex_digit(byte >> 4);
            out += stimmy_hex_digit(byte);
        }
        out += "\"}";
    }
    out += "]}";
    sendJson(200, out);
}

bool integerArg(const String &text, int32_t &number) {
    if (!text.length()) return false;
    char *end;
    errno = 0;
    long parsed = strtol(text.c_str(), &end, 10);
    if (*end || errno == ERANGE || parsed < INT32_MIN || parsed > INT32_MAX) return false;
    number = int32_t(parsed);
    return true;
}

void handleCommand() {
    if (!online()) { sendJson(503, "{\"error\":\"STM32 is offline\"}"); return; }
    if (pending.active) { sendJson(409, "{\"error\":\"A command is already in progress\"}"); return; }
    String action = server.arg("action"), zone = server.arg("zone");
    int32_t kind = 0, index = zone == "A" ? 0 : zone == "B" ? 1 : -1, value = 0;
    if (action == "threshold" && index >= 0 && integerArg(server.arg("value"), value) && value >= 5 && value <= 200)
        kind = CMD_THRESHOLD;
    else if (action == "armed" && index >= 0 && integerArg(server.arg("value"), value) && (value == 0 || value == 1))
        kind = CMD_ARMED;
    else if (action == "countMode" && index == -1 && integerArg(server.arg("value"), value) && (value == 0 || value == 1))
        kind = CMD_COUNT_MODE;
    else if (action == "resetCounts" && index == -1) { kind = CMD_RESET_COUNTS; value = 0; }
    else if (action == "profile" && index == -1 && integerArg(server.arg("value"), value) && value > PROFILE_CUSTOM && value < PROFILE_TOTAL) kind = CMD_PROFILE;
    else if (action == "climateArmed" && index == -1 && integerArg(server.arg("value"), value) && (value == 0 || value == 1)) kind = CMD_CLIMATE_ARMED;
    else if (action == "tempLimit" && index == -1 && integerArg(server.arg("value"), value) && value >= 10 && value <= 60) kind = CMD_TEMP_LIMIT;
    else if (action == "humLimit" && index == -1 && integerArg(server.arg("value"), value) && value >= 20 && value <= 100) kind = CMD_HUM_LIMIT;
    else if (action == "resetStats" && index == -1) { kind = CMD_RESET_STATS; value = 0; }
    else if (action == "keypad" && index >= 0 && integerArg(server.arg("value"), value) && stimmy_valid_key(value)) kind = CMD_KEYPAD;
    else if (action == "screen" && index == -1 && integerArg(server.arg("value"), value) && value >= MODE_CPU && value < MODE_COUNT) kind = CMD_SCREEN;
    else if (action == "selfTest" && index == -1 && integerArg(server.arg("value"), value) && (value == 0 || value == 1)) kind = CMD_SELF_TEST;
    if (!kind) { sendJson(400, "{\"error\":\"Invalid control command\"}"); return; }
    if (!queueCommand(kind, index, value)) { sendJson(500, "{\"error\":\"Could not encode command\"}"); return; }
    String response = "{\"id\":"; response += pending.id; response += '}';
    sendJson(202, response);
}
} // namespace

void setup() {
    Serial.begin(STIMMY_BAUD);
    Serial2.setRxBufferSize(1024);
    Serial2.begin(STIMMY_BAUD, SERIAL_8N1, RX_PIN, TX_PIN);
    nextCommandId = int32_t(esp_random() & 0x3fffffffU);
    WiFi.mode(WIFI_AP);
    const IPAddress dashboardIp(192, 168, 4, 1);
    if (!WiFi.softAPConfig(dashboardIp, dashboardIp, IPAddress(255, 255, 255, 0)))
        Serial.println("STIMMY: Failed to set dashboard address");
    if (!WiFi.softAP(AP_NAME, AP_PASSWORD)) Serial.println("STIMMY: Wi-Fi access point failed");
    server.on("/", HTTP_GET, [] { server.send_P(200, "text/html; charset=utf-8", DASHBOARD_HTML); });
    server.on("/style.css", HTTP_GET, [] { server.send_P(200, "text/css; charset=utf-8", DASHBOARD_CSS); });
    server.on("/app.js", HTTP_GET, [] { server.send_P(200, "application/javascript; charset=utf-8", DASHBOARD_JS); });
    server.on("/api/state", HTTP_GET, handleState);
    server.on("/api/history", HTTP_GET, handleHistory);
    server.on("/api/oled", HTTP_GET, handleOled);
    server.on("/api/command", HTTP_POST, handleCommand);
    server.onNotFound([] { server.send(404, "text/plain", "Not found"); });
    server.begin();
    Serial.print("STIMMY dashboard: http://"); Serial.println(WiFi.softAPIP());
}

void loop() {
    receiveSerial();
    maintainSession();
    server.handleClient();
    delay(2);
}
