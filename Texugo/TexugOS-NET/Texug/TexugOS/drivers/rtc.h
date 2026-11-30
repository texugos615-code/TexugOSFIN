#ifndef TEXUGOS_RTC_H
#define TEXUGOS_RTC_H

#include <stdint.h>

struct rtc_datetime {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
};

int rtc_read_datetime(struct rtc_datetime *datetime);
int rtc_set_datetime(const struct rtc_datetime *datetime);

#endif
