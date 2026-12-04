// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"
#if DISPLAY_ENABLED
#include <Arduino.h>
#include <M5Unified.h>
#include "status_display.h"

namespace statusdisplay {
namespace {

constexpr int kSize = 128;
constexpr uint16_t kBg = TFT_BLACK;
constexpr uint32_t kFrameMs = 100;
constexpr uint8_t kPages = 2;

M5Canvas canvas(&M5.Display);
uint8_t page = 0;
uint32_t lastFrame = 0;
uint8_t lastBrightness = 0;


void chip(int x, int w, const char* label, uint16_t color) {
    canvas.fillRoundRect(x, 2, w, 20, 4, color);
    canvas.setTextColor(color == TFT_YELLOW ? TFT_BLACK : TFT_WHITE, color);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.drawString(label, x + w / 2, 12);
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
    canvas.drawString(text, kSize / 2, 38);
    canvas.setTextSize(1);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(TFT_YELLOW, kBg);
    canvas.drawString(bandName(hz), kSize / 2, 62);
}

// Bottom bar: solid red while transmitting or tuning, flashing red on a fault, otherwise RX.
void drawTxBar(const Info& info) {
    const bool flash = (millis() / 250) % 2 == 0;
    const bool red = info.fault ? flash : (info.tx || info.tune);
    const char* label = info.fault ? "FAULT" : info.tune ? "TUNE" : info.tx ? "TX" : "RX";
    canvas.fillRoundRect(2, 88, kSize - 4, 38, 6, red ? TFT_RED : 0x2104);
    canvas.setTextColor(red ? TFT_WHITE : TFT_GREEN, red ? TFT_RED : 0x2104);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font4);
    canvas.drawString(label, kSize / 2, 107);
}

void drawMain(const Info& info) {
    chip(2, 60, "TCI", !info.wifiUp ? TFT_RED : info.tciUp ? TFT_DARKGREEN : TFT_YELLOW);
    chip(66, 60, "AMP", !info.bleEnabled ? TFT_DARKGREY : info.bleUp ? TFT_DARKGREEN : TFT_YELLOW);
    drawFrequency(info.freqHz);
    if (info.ampPttMode) {
        static const struct { const char* key; const char* text; } kModes[] = {
            {"off", "AMP PTT: OFF"}, {"on", "AMP PTT: ON"}, {"vhf", "AMP PTT: VHF ONLY"}, {"hf", "AMP PTT: HF ONLY"}};
        const char* text = kModes[3].text;
        for (const auto& m : kModes)
            if (!strcmp(m.key, info.ampPttMode)) text = m.text;
        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(info.ampPttBlocked ? TFT_RED : 0xFC60 /* dark orange */, kBg);
        canvas.setTextDatum(middle_center);
        canvas.drawString(text, kSize / 2, 80);
    }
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
    M5.Display.setRotation(3);
    M5.Display.fillScreen(kBg);
    canvas.setColorDepth(16);
    canvas.createSprite(kSize, kSize);
}

void update(const Info& info) {
    M5.update();
    if (M5.BtnA.wasClicked()) page = (page + 1) % kPages;
    const uint32_t now = millis();
    if (now - lastFrame < kFrameMs) return;
    lastFrame = now;
    if (info.brightness != lastBrightness) {
        lastBrightness = info.brightness;
        M5.Display.setBrightness(info.brightness);
    }
    canvas.fillSprite(kBg);
    if (page == 0) drawMain(info);
    else drawDetails(info);
    canvas.pushSprite(0, 0);
}

}  // namespace statusdisplay
#endif
