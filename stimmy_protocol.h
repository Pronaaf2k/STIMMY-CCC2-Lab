#ifndef STIMMY_PROTOCOL_H
#define STIMMY_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

#define STIMMY_BAUD 115200U
#define STIMMY_LINE_SIZE 384U

enum StimmyField {
    F_SEQ, F_UPTIME, F_CLIMATE, F_TEMP, F_HUM,
    F_A_VALID, F_A_DISTANCE, F_A_LIMIT, F_A_ARMED, F_A_NEAR, F_A_MOTION, F_A_SPEED,
    F_B_VALID, F_B_DISTANCE, F_B_LIMIT, F_B_ARMED, F_B_NEAR, F_B_MOTION, F_B_SPEED,
    F_ALARM, F_COUNT_MODE, F_ENTRIES, F_EXITS, F_ACK_ID, F_ACK_STATUS,
    F_PROFILE, F_CLIMATE_ARMED, F_TEMP_LIMIT, F_HUM_LIMIT, F_CLIMATE_ALARM,
    F_A_HITS, F_A_MIN, F_A_NEAR_SECONDS, F_B_HITS, F_B_MIN, F_B_NEAR_SECONDS,
    F_TEMP_MIN, F_TEMP_MAX, F_HUM_MIN, F_HUM_MAX,
    F_TEMP_ALARM, F_HUM_ALARM, F_ALERT_SEQUENCE, F_ALERT_CAUSES,
    F_TEST_ID, F_TEST_STATUS, F_TEST_SECONDS, F_TEST_CHECKS,
    F_TOTAL
};

enum StimmyCommand { CMD_THRESHOLD = 1, CMD_ARMED, CMD_COUNT_MODE, CMD_RESET_COUNTS,
    CMD_PROFILE, CMD_CLIMATE_ARMED, CMD_TEMP_LIMIT, CMD_HUM_LIMIT, CMD_RESET_STATS,
    CMD_KEYPAD, CMD_SCREEN, CMD_SELF_TEST, CMD_TEST_PROBE };
enum StimmyScreen { MODE_CPU, MODE_ENVIRONMENT, MODE_MOTION, MODE_ACTIVITY,
    MODE_RPS, MODE_TTT, MODE_AQUARIUM, MODE_PROFILES, MODE_COUNT };
enum StimmyAlarmCause { ALERT_ZONE_A = 1, ALERT_ZONE_B = 2, ALERT_TEMP = 4, ALERT_HUM = 8 };
enum StimmyTestStatus { TEST_IDLE, TEST_RUNNING, TEST_COMPLETE, TEST_STOPPED };
enum StimmyTestCheck { CHECK_SONAR_A = 1, CHECK_SONAR_B = 2, CHECK_DHT = 4,
    CHECK_OLED_A = 8, CHECK_OLED_B = 16, CHECK_KEYPAD_A = 32,
    CHECK_KEYPAD_B = 64, CHECK_UART_RX = 128 };
#define STIMMY_TEST_SECONDS 20U
#define STIMMY_KEY_HELD 0x100
#define STIMMY_OLED_PAGES 8U
#define STIMMY_OLED_WIDTH 128U
#define STIMMY_OLED_BYTES (STIMMY_OLED_PAGES * STIMMY_OLED_WIDTH)
enum StimmyProfile { PROFILE_CUSTOM, PROFILE_SECURITY, PROFILE_PARKING, PROFILE_DESK,
    PROFILE_DOORWAY, PROFILE_STORAGE, PROFILE_CLIMATE, PROFILE_RANGE, PROFILE_TOTAL };
enum { C_ID, C_KIND, C_ZONE, C_VALUE, C_TOTAL };

/* CRC-16/CCITT-FALSE over the ASCII payload, including its @ prefix. */
static inline uint16_t stimmy_crc(const char *data, size_t size) {
    uint16_t crc = 0xffffU;
    for (size_t i = 0; i < size; ++i) {
        crc ^= (uint16_t)(uint8_t)data[i] << 8;
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint16_t shifted = (uint16_t)(crc << 1);
            crc = (crc & 0x8000U) ? (uint16_t)(shifted ^ 0x1021U) : shifted;
        }
    }
    return crc;
}

/* A complete frame is @T,number,...*HHHH\n or @C,number,...*HHHH\n. */
static inline size_t stimmy_encode(char *out, size_t capacity, char kind,
                                   const int32_t *values, size_t count) {
    if (capacity < 9U) return 0;
    out[0] = '@'; out[1] = kind; out[2] = '\0';
    size_t used = 2;
    for (size_t i = 0; i < count; ++i) {
        int written = snprintf(out + used, capacity - used, ",%ld", (long)values[i]);
        if (written < 0 || (size_t)written >= capacity - used) return 0;
        used += (size_t)written;
    }
    int written = snprintf(out + used, capacity - used, "*%04X\n", (unsigned)stimmy_crc(out, used));
    return written == 6 && (size_t)written < capacity - used ? used + (size_t)written : 0;
}

static inline bool stimmy_decode(char *line, char kind, int32_t *values, size_t count) {
    if (line[0] != '@' || line[1] != kind || line[2] != ',') return false;
    char *star = strchr(line, '*');
    if (!star || strlen(star + 1) != 4U) return false;
    char *crc_end;
    unsigned long expected = strtoul(star + 1, &crc_end, 16);
    if (*crc_end || expected != stimmy_crc(line, (size_t)(star - line))) return false;
    *star = '\0';
    char *cursor = line + 2;
    for (size_t i = 0; i < count; ++i) {
        if (*cursor++ != ',') return false;
        if ((*cursor < '0' || *cursor > '9') && *cursor != '-') return false;
        char *end;
        errno = 0;
        long value = strtol(cursor, &end, 10);
        if (end == cursor || errno == ERANGE || value < INT32_MIN || value > INT32_MAX) return false;
        values[i] = (int32_t)value;
        cursor = end;
    }
    return *cursor == '\0';
}

static inline bool stimmy_valid_key(int32_t value) {
    if (value < 0 || value > (STIMMY_KEY_HELD | 0xff)) return false;
    char key = (char)(value & 0xff);
    if (key == 0 || !strchr("0123456789ABCD*#", key)) return false;
    return !(value & STIMMY_KEY_HELD) || key == 'A' || key == 'B' || key == 'C' || key == '#';
}

/* Send one SSD1306 page at a time. Fixed-width hexadecimal keeps arbitrary
 * framebuffer bytes out of the serial line delimiters. Each page has its CRC. */
static inline char stimmy_hex_digit(unsigned value) {
    return "0123456789ABCDEF"[value & 15U];
}

static inline int stimmy_hex_value(char digit) {
    if (digit >= '0' && digit <= '9') return digit - '0';
    if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
    return -1;
}

static inline size_t stimmy_encode_oled(char *line, size_t capacity, unsigned display,
        unsigned page, bool present, const uint8_t *pixels) {
    const size_t payload = 9U + 2U * STIMMY_OLED_WIDTH;
    if (capacity < payload + 7U || display > 1U || page >= STIMMY_OLED_PAGES) return 0;
    memcpy(line, "@O,0,0,0,", 9);
    line[3] = '0' + display; line[5] = '0' + page; line[7] = present ? '1' : '0';
    for (unsigned i = 0; i < STIMMY_OLED_WIDTH; i++) {
        line[9U + i * 2U] = stimmy_hex_digit(pixels[i] >> 4);
        line[10U + i * 2U] = stimmy_hex_digit(pixels[i]);
    }
    snprintf(line + payload, capacity - payload, "*%04X\n", (unsigned)stimmy_crc(line, payload));
    return payload + 6U;
}

static inline bool stimmy_decode_oled(const char *line, unsigned *display, unsigned *page,
        bool *present, uint8_t *pixels) {
    const size_t payload = 9U + 2U * STIMMY_OLED_WIDTH;
    if (strlen(line) != payload + 5U || memcmp(line, "@O,", 3) ||
        line[3] < '0' || line[3] > '1' || line[4] != ',' ||
        line[5] < '0' || line[5] > '7' || line[6] != ',' ||
        line[7] < '0' || line[7] > '1' || line[8] != ',' || line[payload] != '*') return false;
    unsigned crc = 0;
    for (size_t i = payload + 1U; i < payload + 5U; i++) {
        int digit = stimmy_hex_value(line[i]);
        if (digit < 0) return false;
        crc = (crc << 4) | (unsigned)digit;
    }
    if (crc != stimmy_crc(line, payload)) return false;
    for (unsigned i = 0; i < STIMMY_OLED_WIDTH; i++) {
        int high = stimmy_hex_value(line[9U + i * 2U]);
        int low = stimmy_hex_value(line[10U + i * 2U]);
        if (high < 0 || low < 0) return false;
        pixels[i] = (uint8_t)((high << 4) | low);
    }
    *display = (unsigned)(line[3] - '0'); *page = (unsigned)(line[5] - '0');
    *present = line[7] == '1';
    return true;
}

#endif
