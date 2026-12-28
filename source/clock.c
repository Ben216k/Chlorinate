#include <switch.h>

#include <stdio.h>

#include "crash.h"

void fileTime(int64_t time, char out[24]) {
    TimeCalendarTime t;
    TimeCalendarAdditionalInfo info;
    if (R_FAILED(timeToCalendarTimeWithMyRule(time, &t, &info))) snprintf(out, 24, "%lld", (long long)time);
    else
        snprintf(out, 24, "%04u-%02u-%02u %02u-%02u-%02u", t.year, t.month, t.day, t.hour, t.minute, t.second);
}
