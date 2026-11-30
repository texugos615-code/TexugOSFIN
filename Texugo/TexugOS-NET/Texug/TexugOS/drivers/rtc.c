#include <stdint.h>

#include "rtc.h"

#define CMOS_INDEX_PORT 0x70u
#define CMOS_DATA_PORT 0x71u
#define CMOS_SECONDS 0x00u
#define CMOS_MINUTES 0x02u
#define CMOS_HOURS 0x04u
#define CMOS_DAY 0x07u
#define CMOS_MONTH 0x08u
#define CMOS_YEAR 0x09u
#define CMOS_STATUS_A 0x0au
#define CMOS_STATUS_B 0x0bu
#define CMOS_CENTURY 0x32u
#define CMOS_UPDATE_IN_PROGRESS 0x80u
#define CMOS_SET_TIME 0x80u
#define CMOS_BINARY_MODE 0x04u
#define CMOS_24_HOUR_MODE 0x02u
#define RTC_WAIT_LIMIT 100000u

static void out8(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static uint8_t in8(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static uint8_t cmos_read(uint8_t reg)
{
    uint8_t previous = in8(CMOS_INDEX_PORT);
    out8(CMOS_INDEX_PORT, (uint8_t)((previous & 0x80u) | reg));
    uint8_t value = in8(CMOS_DATA_PORT);
    out8(CMOS_INDEX_PORT, previous);
    return value;
}

static void cmos_write(uint8_t reg, uint8_t value)
{
    uint8_t previous = in8(CMOS_INDEX_PORT);
    out8(CMOS_INDEX_PORT, (uint8_t)((previous & 0x80u) | reg));
    out8(CMOS_DATA_PORT, value);
    out8(CMOS_INDEX_PORT, previous);
}

static int wait_for_update(void)
{
    for (uint32_t attempt = 0u; attempt < RTC_WAIT_LIMIT; ++attempt) {
        if ((cmos_read(CMOS_STATUS_A) & CMOS_UPDATE_IN_PROGRESS) == 0u) {
            return 1;
        }
    }
    return 0;
}

static uint8_t decode_value(uint8_t value, int binary_mode)
{
    return binary_mode
               ? value
               : (uint8_t)((value & 0x0fu) + ((value >> 4) * 10u));
}

static uint8_t encode_value(uint8_t value, int binary_mode)
{
    return binary_mode
               ? value
               : (uint8_t)(((value / 10u) << 4) | (value % 10u));
}

static int is_leap_year(uint16_t year)
{
    return year % 4u == 0u &&
           (year % 100u != 0u || year % 400u == 0u);
}

static uint8_t days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t month_days[12] = {
        31u, 28u, 31u, 30u, 31u, 30u,
        31u, 31u, 30u, 31u, 30u, 31u,
    };
    if (month == 2u && is_leap_year(year)) {
        return 29u;
    }
    return month >= 1u && month <= 12u ? month_days[month - 1u] : 0u;
}

static int valid_datetime(const struct rtc_datetime *datetime)
{
    return datetime != 0 &&
           datetime->year >= 1900u && datetime->year <= 2099u &&
           datetime->month >= 1u && datetime->month <= 12u &&
           datetime->day >= 1u &&
           datetime->day <= days_in_month(datetime->year, datetime->month) &&
           datetime->hour <= 23u && datetime->minute <= 59u &&
           datetime->second <= 59u;
}

int rtc_read_datetime(struct rtc_datetime *datetime)
{
    if (datetime == 0) {
        return 0;
    }

    for (uint32_t attempt = 0u; attempt < 8u; ++attempt) {
        if (!wait_for_update()) {
            return 0;
        }
        uint8_t seconds = cmos_read(CMOS_SECONDS);
        uint8_t minutes = cmos_read(CMOS_MINUTES);
        uint8_t hours = cmos_read(CMOS_HOURS);
        uint8_t day = cmos_read(CMOS_DAY);
        uint8_t month = cmos_read(CMOS_MONTH);
        uint8_t year = cmos_read(CMOS_YEAR);
        uint8_t century = cmos_read(CMOS_CENTURY);
        uint8_t status_b = cmos_read(CMOS_STATUS_B);
        uint8_t final_seconds = cmos_read(CMOS_SECONDS);
        if ((cmos_read(CMOS_STATUS_A) & CMOS_UPDATE_IN_PROGRESS) != 0u ||
            seconds != final_seconds) {
            continue;
        }

        int binary_mode = (status_b & CMOS_BINARY_MODE) != 0u;
        int mode_24_hour = (status_b & CMOS_24_HOUR_MODE) != 0u;
        uint8_t hour_pm = hours & 0x80u;
        hours = decode_value((uint8_t)(hours & 0x7fu), binary_mode);
        if (!mode_24_hour) {
            if (hours < 1u || hours > 12u) {
                return 0;
            }
            hours = (uint8_t)(hours % 12u);
            if (hour_pm != 0u) {
                hours = (uint8_t)(hours + 12u);
            }
        }

        uint16_t decoded_year = decode_value(year, binary_mode);
        uint16_t decoded_century = decode_value(century, binary_mode);
        uint16_t full_year =
            decoded_century >= 19u && decoded_century <= 20u
                ? (uint16_t)(decoded_century * 100u + decoded_year)
                : (uint16_t)(2000u + decoded_year);
        struct rtc_datetime result = {
            .year = full_year,
            .month = decode_value(month, binary_mode),
            .day = decode_value(day, binary_mode),
            .hour = hours,
            .minute = decode_value(minutes, binary_mode),
            .second = decode_value(seconds, binary_mode),
        };
        if (!valid_datetime(&result)) {
            return 0;
        }
        *datetime = result;
        return 1;
    }
    return 0;
}

int rtc_set_datetime(const struct rtc_datetime *datetime)
{
    if (!valid_datetime(datetime) || !wait_for_update()) {
        return 0;
    }

    uint8_t status_b = cmos_read(CMOS_STATUS_B);
    int binary_mode = (status_b & CMOS_BINARY_MODE) != 0u;
    int mode_24_hour = (status_b & CMOS_24_HOUR_MODE) != 0u;
    cmos_write(CMOS_STATUS_B, (uint8_t)(status_b | CMOS_SET_TIME));

    uint8_t hours = datetime->hour;
    if (!mode_24_hour) {
        uint8_t is_pm = hours >= 12u ? 0x80u : 0u;
        hours = (uint8_t)(hours % 12u);
        if (hours == 0u) {
            hours = 12u;
        }
        hours = (uint8_t)(encode_value(hours, binary_mode) | is_pm);
    } else {
        hours = encode_value(hours, binary_mode);
    }

    cmos_write(CMOS_SECONDS, encode_value(datetime->second, binary_mode));
    cmos_write(CMOS_MINUTES, encode_value(datetime->minute, binary_mode));
    cmos_write(CMOS_HOURS, hours);
    cmos_write(CMOS_DAY, encode_value(datetime->day, binary_mode));
    cmos_write(CMOS_MONTH, encode_value(datetime->month, binary_mode));
    cmos_write(CMOS_YEAR,
               encode_value((uint8_t)(datetime->year % 100u), binary_mode));
    cmos_write(CMOS_CENTURY,
               encode_value((uint8_t)(datetime->year / 100u), binary_mode));
    cmos_write(CMOS_STATUS_B, status_b);
    return wait_for_update();
}
