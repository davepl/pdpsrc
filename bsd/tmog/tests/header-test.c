/* Test the actual production helper with changing external observations. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include <assert.h>

static char hostname[] = "minerva";
static struct timeval boottime = {100, 0};
static int screen_cols = 132;
static int hz = 60, interval_valid;
static long interval_ticks;
static time_t clock_now;
static time_t sample_time = 1000;
static int sample_users = 2, sample_result = 1;
static long sample_loads[3] = {10, 20, 30};
static char *sample_zone = "PST";
static int time_calls, user_calls, load_calls, calendar_calls, format_calls;

static time_t fake_time(time_t *dest)
{
    time_calls++;
    *dest = sample_time;
    return sample_time;
}
static int user_count(void) { user_calls++; return sample_users; }
static int load_sample(long *loads)
{
    int i;
    load_calls++;
    /* A failed query must leave the caller's zeroes alone. */
    if (sample_result)
        for (i = 0; i < 3; i++) loads[i] = sample_loads[i];
    return sample_result;
}
static struct tm *fake_localtime(time_t *now)
{
    static struct tm tm;
    calendar_calls++;
    memset(&tm, 0, sizeof(tm));
    tm.tm_hour = 1; tm.tm_min = 2; tm.tm_sec = *now % 60;
    tm.tm_zone = sample_zone;
    return &tm;
}
static int counted_sprintf(char *dest, const char *fmt, ...)
{
    va_list args;
    int result;
    format_calls++;
    va_start(args, fmt);
    result = vsprintf(dest, fmt, args);
    va_end(args);
    return result;
}
#define time fake_time
#define localtime fake_localtime
#undef sprintf
#define sprintf counted_sprintf
#include "header-under-test.h"
#undef time
#undef localtime
#undef sprintf

static void check(char *expected, char *expected_second, int cache_hit)
{
    static int calls;
    static char *stable, *stable_second;
    int old_calendar = calendar_calls, old_format = format_calls;
    char *second = NULL;
    char *text = header_text(&second);
    calls++;
    assert(time_calls == calls && user_calls == calls && load_calls == calls);
    /* Process ages are measured from the same reading of the clock. */
    assert(clock_now == sample_time);
    if (strcmp(text, expected) || strcmp(second, expected_second))
        fprintf(stderr, "case %d\nactual: %s\n        %s\nexpect: %s\n        %s\n",
            calls, text, second, expected, expected_second);
    assert(!strcmp(text, expected));
    assert(!strcmp(second, expected_second));
    if (stable) assert(text == stable && second == stable_second);
    stable = text;
    stable_second = second;
    if (cache_hit) {
        assert(calendar_calls == old_calendar && format_calls == old_format);
    } else {
        assert(calendar_calls == old_calendar + 1 && format_calls > old_format);
    }
}

int main(void)
{
    /* The first screen has no interval, so nothing was sampled over it. */
    check("minerva - 01:02:40 PST up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30", 0);
    check("minerva - 01:02:40 PST up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30", 1);
    interval_valid = 1;
    interval_ticks = 60;
    check("minerva - 01:02:40 PST up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30     CPU sampled over 1.0 seconds", 0);
    check("minerva - 01:02:40 PST up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30     CPU sampled over 1.0 seconds", 1);
    interval_ticks = 93;
    check("minerva - 01:02:40 PST up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30     CPU sampled over 1.5 seconds", 0);
    /* Too narrow for either full line: a shorter first, a plain second. */
    screen_cols = 40;
    check("minerva 01:02:40 up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30", 0);
    check("minerva 01:02:40 up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30", 1);
    sample_time++;
    check("minerva 01:02:41 up 0d 00:15, 2 users",
        "Load average: 0.10, 0.20, 0.30", 0);
    screen_cols = 80;
    sample_users = 1;
    check("minerva - 01:02:41 PST up 0d 00:15, 1 user",
        "Load average: 0.10, 0.20, 0.30     CPU sampled over 1.5 seconds", 0);
    sample_loads[2] = 1234;
    check("minerva - 01:02:41 PST up 0d 00:15, 1 user",
        "Load average: 0.10, 0.20, 12.34     CPU sampled over 1.5 seconds", 0);
    sample_result = 0;
    check("minerva - 01:02:41 PST up 0d 00:15, 1 user",
        "Load average: unavailable     CPU sampled over 1.5 seconds", 0);
    check("minerva - 01:02:41 PST up 0d 00:15, 1 user",
        "Load average: unavailable     CPU sampled over 1.5 seconds", 1);
    sample_result = 1;
    check("minerva - 01:02:41 PST up 0d 00:15, 1 user",
        "Load average: 0.10, 0.20, 12.34     CPU sampled over 1.5 seconds", 0);
    /* A lost interval, as after a counter wrap, withdraws its length. */
    interval_valid = 0;
    check("minerva - 01:02:41 PST up 0d 00:15, 1 user",
        "Load average: 0.10, 0.20, 12.34", 0);
    interval_valid = 1;
    interval_ticks = 108000;
    check("minerva - 01:02:41 PST up 0d 00:15, 1 user",
        "Load average: 0.10, 0.20, 12.34     CPU sampled over 1800.0 seconds", 0);
    /* Days of uptime, and a machine whose zone has no name. The fake
     * calendar's seconds are the clock modulo 60: boot at 100 plus 39. */
    sample_time = 100 + 4 * 86400L + 6 * 3600L + 20 * 60L + 39;
    sample_zone = "";
    sample_users = 0;
    check("minerva - 01:02:19 up 4d 06:20, 0 users",
        "Load average: 0.10, 0.20, 12.34     CPU sampled over 1800.0 seconds", 0);
    sample_zone = NULL;
    sample_time++;
    check("minerva - 01:02:20 up 4d 06:20, 0 users",
        "Load average: 0.10, 0.20, 12.34     CPU sampled over 1800.0 seconds", 0);
    puts("header cache passed: every call samples all inputs; unchanged hits avoid");
    puts("calendar/format calls; time, users, loads, interval, failure/recovery and resize invalidate");
    return 0;
}
