// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"
#if DISPLAY_ENABLED
#include <Arduino.h>
#include <M5Unified.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "status_display.h"

namespace statusdisplay {
namespace {

constexpr int kSize = 128;
constexpr uint16_t kBg = TFT_BLACK;
constexpr uint32_t kFrameMs = 100;
constexpr uint32_t kResultFlashMs = 600;
constexpr uint8_t kPages = 5;

M5Canvas canvas(&M5.Display);
uint8_t page = 0;
uint32_t lastFrame = 0;
uint8_t lastBrightness = 0;
enum class Selection { Idle, Pending, Connecting, Connected, Timeout, SaveFailed, WifiFailed, LinkFailed };
Selection selection = Selection::Idle;
uint32_t selectionTime = 0;
bool resultFlash = false;
uint32_t resultFlashTime = 0;
String selectedHost;
String selectedName;
uint16_t selectedPort = 0;

struct Snapshot {
    Info info;
    char ip[16];
    char wifiReason[64];
    char hosts[3][64];
    char names[3][11];
    char ampPttMode[8];
    uint32_t selectionReply;
    bool selectionSaved;
};
QueueHandle_t infoQueue = nullptr;
QueueHandle_t selectionQueue = nullptr;
uint32_t selectionReply = 0;  // Written only by the main task.
bool selectionSaved = false;

uint8_t updateScreen(const Info& info);
void applySelectionReply(bool saved);

void displayTask(void*) {
    Snapshot snapshot{};
    uint32_t lastReply = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        Snapshot next;
        if (xQueueReceive(infoQueue, &next, 0) == pdTRUE) snapshot = next;
        snapshot.info.ip = snapshot.ip;
        snapshot.info.wifiReason = snapshot.wifiReason;
        snapshot.info.ampPttMode = snapshot.ampPttMode[0] ? snapshot.ampPttMode : nullptr;
        for (uint8_t i = 0; i < 3; ++i) {
            snapshot.info.tciHosts[i] = snapshot.hosts[i];
            snapshot.info.tciNames[i] = snapshot.names[i];
        }
        if (snapshot.selectionReply != lastReply) {
            lastReply = snapshot.selectionReply;
            applySelectionReply(snapshot.selectionSaved);
        }
        const uint8_t requested = updateScreen(snapshot.info);
        if (requested) {
            selection = Selection::Pending;
            xQueueOverwrite(selectionQueue, &requested);
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(5));
    }
}

void showResult(Selection result) {
    selection = result;
    resultFlash = true;
    resultFlashTime = millis();
    lastFrame = resultFlashTime - kFrameMs;
}

void drawResult() {
    const bool success = selection == Selection::Connected;
    const uint16_t background = success ? TFT_GREEN : TFT_RED;
    canvas.fillSprite(background);
    canvas.setTextColor(success ? TFT_BLACK : TFT_WHITE, background);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font4);
    if (success) {
        canvas.setTextSize(0.9f);
        canvas.drawString("Connected", kSize / 2, kSize / 2);
    } else {
        canvas.setTextSize(0.9f);
        canvas.drawString("Connection", kSize / 2, 48);
        canvas.drawString("Failed", kSize / 2, 80);
    }
    canvas.setTextSize(1);
}

void chip(int x, int w, const char* label, uint16_t color, const char* name = nullptr) {
    canvas.fillRoundRect(x, 2, w, 38, 4, color);
    canvas.setTextColor(color == TFT_YELLOW ? TFT_BLACK : TFT_WHITE, color);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.drawString(label, x + w / 2, name ? 12 : 21);
    if (name) {
        float size = 1;
        while (size > 0.5f) {
            canvas.setTextSize(size);
            if (canvas.textWidth(name) <= w - 4) break;
            size -= 0.05f;
        }
        canvas.drawString(name, x + w / 2, 29);
        canvas.setTextSize(1);
    }
}

struct Band {
    uint64_t loHz, hiHz;
    const char* name;
};

const Band kBands[] = {
    {135700ULL, 137800ULL, "2200M"},         {472000ULL, 479000ULL, "630M"},
    {1800000ULL, 2000000ULL, "160M"},        {3500000ULL, 4000000ULL, "80M"},
    {5060000ULL, 5450000ULL, "60M"},         {7000000ULL, 7300000ULL, "40M"},
    {10100000ULL, 10150000ULL, "30M"},       {14000000ULL, 14350000ULL, "20M"},
    {18068000ULL, 18168000ULL, "17M"},       {21000000ULL, 21450000ULL, "15M"},
    {24890000ULL, 24990000ULL, "12M"},       {28000000ULL, 29700000ULL, "10M"},
    {50000000ULL, 54000000ULL, "6M"},        {144000000ULL, 148000000ULL, "2M"},
    {222000000ULL, 225000000ULL, "1.25M"},   {420000000ULL, 450000000ULL, "70CM"},
    {902000000ULL, 928000000ULL, "33CM"},    {1240000000ULL, 1300000000ULL, "23CM"},
    {2300000000ULL, 2450000000ULL, "13CM"},  {3300000000ULL, 3500000000ULL, "9CM"},
    {5650000000ULL, 5925000000ULL, "6CM"},   {10000000000ULL, 10500000000ULL, "3CM"},
    {24000000000ULL, 24250000000ULL, "1.2CM"}, {47000000000ULL, 47200000000ULL, "6MM"},
    {75500000000ULL, 81000000000ULL, "4MM"}, {122000000000ULL, 123000000000ULL, "2.5MM"},
    {134000000000ULL, 141000000000ULL, "2MM"}, {241000000000ULL, 250000000000ULL, "1MM"},
};

const char* bandName(uint64_t hz) {
    for (const Band& band : kBands)
        if (hz >= band.loHz && hz <= band.hiHz) return band.name;
    return "";
}

// MHz below 1 GHz, GHz above; 5 decimals (10 Hz / 10 kHz resolution) keeps 122 GHz on one line.
void drawFrequency(uint64_t hz) {
    char text[24];
    if (!hz) strcpy(text, "---");
    else if (hz < 1000000000ULL)
        snprintf(text, sizeof(text), "%u.%05u MHz", static_cast<unsigned>(hz / 1000000),
                 static_cast<unsigned>(hz % 1000000 / 10));
    else
        snprintf(text, sizeof(text), "%u.%05u GHz", static_cast<unsigned>(hz / 1000000000ULL),
                 static_cast<unsigned>(hz % 1000000000ULL / 10000));
    canvas.setFont(&fonts::Font2);
    float size = 2.0f;
    for (; size > 1.0f; size -= 0.05f) {
        canvas.setTextSize(size);
        if (canvas.textWidth(text) <= kSize - 4) break;
    }
    canvas.setTextColor(TFT_CYAN, kBg);
    canvas.setTextDatum(middle_center);
    canvas.drawString(text, kSize / 2, 57);
    canvas.setTextSize(1);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(TFT_YELLOW, kBg);
    canvas.drawString(bandName(hz), kSize / 2, 85);
}

// Bottom bar: solid red while transmitting or tuning, flashing red on a fault, otherwise RX.
void drawTxBar(const Info& info) {
    const bool flash = (millis() / 250) % 2 == 0;
    const bool red = info.fault ? flash : (info.tx || info.tune);
    const char* label = info.fault ? "FAULT" : info.tune ? "TUNE" : info.tx ? "TX" : "RX";
    canvas.fillRoundRect(2, 100, kSize - 4, 26, 6, red ? TFT_RED : 0x2104);
    canvas.setTextColor(red ? TFT_WHITE : TFT_GREEN, red ? TFT_RED : 0x2104);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font4);
    canvas.setTextSize(0.9f);
    canvas.drawString(label, kSize / 2, 115);
    canvas.setTextSize(1);
}

void drawMain(const Info& info) {
    chip(2, 60, "TCI", !info.wifiUp ? TFT_RED : info.tciUp ? TFT_DARKGREEN : TFT_YELLOW,
         info.tciNames[0][0] ? info.tciNames[0] : "(unnamed)");
    chip(66, 60, "AMP", !info.bleEnabled ? TFT_DARKGREY : info.bleUp ? TFT_DARKGREEN : TFT_YELLOW);
    drawFrequency(info.freqHz);
    drawTxBar(info);
}

void drawLine(int y, const char* label, const char* value, uint16_t color = TFT_WHITE) {
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(top_left);
    canvas.setTextColor(TFT_LIGHTGREY, kBg);
    canvas.drawString(label, 1, y);
    canvas.setTextColor(color, kBg);
    canvas.drawString(value, 32, y);
}

void drawDetails(const Info& info) {
    char value[24];
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(TFT_YELLOW, kBg);
    canvas.setTextDatum(top_center);
    canvas.drawString("Details", kSize / 2, 2);
    drawLine(22, "IP", info.wifiUp ? info.ip : "no Wi-Fi", info.wifiUp ? TFT_WHITE : TFT_RED);
    snprintf(value, sizeof(value), "%d dBm", info.rssi);
    drawLine(38, "RSSI", info.wifiUp ? value : "-");
    drawLine(54, "TCI", info.tciUp ? "connected" : "down", info.tciUp ? TFT_GREEN : TFT_YELLOW);
    drawLine(70, "AMP", !info.bleEnabled ? "off" : info.bleUp ? "connected" : "down",
             info.bleUp ? TFT_GREEN : TFT_YELLOW);
    snprintf(value, sizeof(value), "%lu.%lu ms (%lu)", static_cast<unsigned long>(info.keyDownMaxUs / 1000),
             static_cast<unsigned long>(info.keyDownMaxUs % 1000 / 100), static_cast<unsigned long>(info.keyDownCount));
    drawLine(86, "Dn", value);
    snprintf(value, sizeof(value), "%lu.%lu ms (%lu)", static_cast<unsigned long>(info.keyUpMaxUs / 1000),
             static_cast<unsigned long>(info.keyUpMaxUs % 1000 / 100), static_cast<unsigned long>(info.keyUpCount));
    drawLine(102, "Up", value);
}

void centered(int y, const String& text, uint16_t color) {
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(top_center);
    canvas.setTextColor(color, kBg);
    float size = 1.0f;
    while (size > 0.5f) {
        canvas.setTextSize(size);
        if (canvas.textWidth(text) <= kSize - 4) break;
        size -= 0.05f;
    }
    canvas.drawString(text, kSize / 2, y);
    canvas.setTextSize(1);
}

void drawServer(const Info& info) {
    const uint8_t slot = page - 2;
    const bool busy = selection != Selection::Idle;
    const char* host = busy ? selectedHost.c_str() : info.tciHosts[slot];
    const uint16_t port = busy ? selectedPort : info.tciPorts[slot];
    const char* name = busy ? selectedName.c_str() : info.tciNames[slot];
    centered(0, "TCI " + String(slot + 1) + ": " + (name[0] ? name : "(unnamed)"), TFT_YELLOW);
    centered(18, port ? String(host) : "(empty)", TFT_WHITE);
    centered(36, port ? "Port " + String(port) : "Set via console/web", TFT_LIGHTGREY);
    if (info.ampPttMode) {
        static const struct { const char* key; const char* text; } kModes[] = {
            {"off", "AMP PTT: OFF"}, {"on", "AMP PTT: ON"}, {"vhf", "AMP PTT: VHF ONLY"}, {"hf", "AMP PTT: HF ONLY"}};
        const char* text = kModes[3].text;
        for (const auto& mode : kModes)
            if (!strcmp(mode.key, info.ampPttMode)) text = mode.text;
        centered(54, text, info.ampPttBlocked ? TFT_RED : 0xFC60);
    }
    if (!info.wifiUp) {
        centered(72, "Wi-Fi disconnected", TFT_RED);
        centered(90, info.wifiReason, TFT_RED);
        centered(106, "Selection disabled", TFT_LIGHTGREY);
    } else {
        switch (selection) {
        case Selection::Pending:
            centered(72, "Selecting...", TFT_YELLOW);
            break;
        case Selection::Connecting:
            centered(72, "Connecting...", TFT_YELLOW);
            centered(90, String((millis() - selectionTime) / 1000) + " seconds", TFT_WHITE);
            break;
        case Selection::Connected:
            centered(72, "TCI connected", TFT_GREEN);
            centered(90, "Returning home...", TFT_WHITE);
            break;
        case Selection::Timeout:
            centered(72, "Connection timeout", TFT_RED);
            centered(90, "Retrying in background", TFT_LIGHTGREY);
            centered(106, "Hold to retry", TFT_WHITE);
            break;
        case Selection::SaveFailed:
            centered(72, "Flash save failed", TFT_RED);
            centered(106, "Hold to retry", TFT_WHITE);
            break;
        case Selection::WifiFailed:
            centered(72, "Wi-Fi link was lost", TFT_RED);
            centered(106, "Hold to retry", TFT_WHITE);
            break;
        case Selection::LinkFailed:
            centered(72, "TCI link was lost", TFT_RED);
            centered(106, "Hold to retry", TFT_WHITE);
            break;
        default:
            centered(72, slot == 0 && port ? "Active target" : "Recent server", TFT_CYAN);
            centered(90, "Click: next page", TFT_LIGHTGREY);
            if (port) centered(106, "Hold: select", TFT_WHITE);
            break;
        }
    }
}

}  // namespace

void begin() {
    auto cfg = M5.config();
    cfg.serial_baudrate = 0;  // main.cpp owns the serial port
    cfg.internal_imu = false;
    cfg.internal_rtc = false;
    cfg.internal_spk = false;
    cfg.internal_mic = false;
    cfg.output_power = false;
    M5.begin(cfg);
    M5.BtnA.setDebounceThresh(5);
    M5.BtnA.setHoldThresh(800);
    M5.Display.setRotation(3);
    M5.Display.fillScreen(kBg);
    canvas.setColorDepth(16);
    canvas.createSprite(kSize, kSize);
    infoQueue = xQueueCreate(1, sizeof(Snapshot));
    selectionQueue = xQueueCreate(1, sizeof(uint8_t));
    if (!infoQueue || !selectionQueue ||
        xTaskCreate(displayTask, "display", 6144, nullptr, 1, nullptr) != pdPASS) {
        Serial.println("ERROR could not start display/button task");
        if (infoQueue) vQueueDelete(infoQueue);
        if (selectionQueue) vQueueDelete(selectionQueue);
        infoQueue = selectionQueue = nullptr;
    }
}

namespace {

void applySelectionReply(bool saved) {
    if (saved) page = 2;  // A selected server moves to the most-recent slot.
    resultFlash = false;
    selection = Selection::Connecting;
    selectionTime = millis();
    if (!saved) showResult(Selection::SaveFailed);
}

uint8_t updateScreen(const Info& info) {
    M5.update();
    const uint32_t now = millis();
    uint8_t requested = 0;
    const bool pageClicked = M5.BtnA.wasClicked() && !resultFlash;
    if (pageClicked) {
        page = (page + 1) % kPages;
        selection = Selection::Idle;
    }
    if (!resultFlash && page >= 2 && M5.BtnA.wasHold() && info.wifiUp && info.tciPorts[page - 2] &&
        selection != Selection::Pending && selection != Selection::Connecting && selection != Selection::Connected) {
        requested = page - 1;
        selectedHost = info.tciHosts[page - 2];
        selectedName = info.tciNames[page - 2];
        selectedPort = info.tciPorts[page - 2];
    }
    if (resultFlash) {
        if (now - resultFlashTime >= kResultFlashMs) {
            resultFlash = false;
            selectionTime = now;
            lastFrame = now - kFrameMs;
        }
    } else if (selection == Selection::Connecting) {
        if (!info.wifiUp) {
            showResult(Selection::WifiFailed);
        } else if (info.tciUp) {
            showResult(Selection::Connected);
        } else if (now - selectionTime >= 20000) {
            showResult(Selection::Timeout);
        }
    } else if (selection == Selection::Connected) {
        if (!info.wifiUp) {
            showResult(Selection::WifiFailed);
        } else if (!info.tciUp) {
            showResult(Selection::LinkFailed);
        } else if (M5.BtnA.isPressed()) {
            selectionTime = now;
        } else if (now - selectionTime >= 1200) {
            page = 0;
            selection = Selection::Idle;
        }
    }
    if (!pageClicked && now - lastFrame < kFrameMs) return requested;
    lastFrame = now;
    if (info.brightness != lastBrightness) {
        lastBrightness = info.brightness;
        M5.Display.setBrightness(info.brightness);
    }
    canvas.fillSprite(kBg);
    if (resultFlash) drawResult();
    else if (page == 0) drawMain(info);
    else if (page == 1) drawDetails(info);
    else drawServer(info);
    canvas.pushSprite(0, 0);
    return requested;
}

}  // namespace

void selectionStarted(bool saved) {
    selectionSaved = saved;
    ++selectionReply;
}

uint8_t update(const Info& info) {
    if (!infoQueue || !selectionQueue) return 0;  // Startup failure was reported by begin().
    // Queue items own their strings; callers' temporary strings cannot cross task boundaries.
    Snapshot snapshot{};
    snapshot.info = info;
    snprintf(snapshot.ip, sizeof(snapshot.ip), "%s", info.ip ? info.ip : "");
    snprintf(snapshot.wifiReason, sizeof(snapshot.wifiReason), "%s", info.wifiReason ? info.wifiReason : "");
    snprintf(snapshot.ampPttMode, sizeof(snapshot.ampPttMode), "%s", info.ampPttMode ? info.ampPttMode : "");
    for (uint8_t i = 0; i < 3; ++i) {
        snprintf(snapshot.hosts[i], sizeof(snapshot.hosts[i]), "%s", info.tciHosts[i] ? info.tciHosts[i] : "");
        snprintf(snapshot.names[i], sizeof(snapshot.names[i]), "%s", info.tciNames[i] ? info.tciNames[i] : "");
    }
    snapshot.selectionReply = selectionReply;
    snapshot.selectionSaved = selectionSaved;
    xQueueOverwrite(infoQueue, &snapshot);
    uint8_t requested = 0;
    xQueueReceive(selectionQueue, &requested, 0);
    return requested;
}

}  // namespace statusdisplay
#endif
