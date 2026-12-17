/*
 * Builds the settings record that tools/zqclock_flash_settings.py --image
 * must place at 0x0800F800, with the firmware's own code: settings_set for
 * the settings file, calib_plausible for the calibration file, and
 * settings_encode. The test settings_image (CMakeLists.txt) compares the
 * two byte for byte.
 *
 * Usage: settings_record <calibration file> <settings file> <record.bin>
 */
#include "core/calibration.h"
#include "core/settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// KEY=VALUE lines of a file, # lines and empty lines skipped; calls f for each
static int each_line(const char* path, int (*f)(const char* key, const char* value, void* ctx), void* ctx)
{
    FILE* in = fopen(path, "r");
    if (!in) return 1;
    char line[128];
    int  rc = 0;
    while (!rc && fgets(line, sizeof(line), in)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0' || line[0] == '#') continue;
        char* eq = strchr(line, '=');
        if (!eq) {
            rc = 1;
            break;
        }
        *eq = '\0';
        rc  = f(line, eq + 1, ctx);
    }
    fclose(in);
    return rc;
}

static int set_one(const char* key, const char* value, void* ctx)
{
    return settings_set((settings_t*)ctx, key, value) == SETTINGS_SET_OK ? 0 : 1;
}

// K in ppt per step with up to three decimals, as the CAL command takes it
static long milli(const char* t)
{
    const double v = strtod(t, NULL);
    return (long)(v * 1000.0 + (v < 0 ? -0.5 : 0.5));
}

static int cal_one(const char* key, const char* value, void* ctx)
{
    settings_t* s = ctx;
    if (strcmp(key, "KF") == 0) return atoi(value) == CALIB_FORMAT ? 0 : 1;
    if (strcmp(key, "K") == 0) s->k_ppt_e3 = (int32_t)milli(value);
    else if (strcmp(key, "Z") == 0) s->pwm0 = (uint16_t)atoi(value);
    else if (strcmp(key, "KT") == 0) s->cal_settle_s = (uint16_t)atoi(value);
    else return 1;
    return 0;
}

int main(int argc, char** argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: settings_record <calibration file> <settings file> <record.bin>\n");
        return 2;
    }
    settings_t s;
    settings_defaults(&s);
    if (each_line(argv[1], cal_one, &s) || each_line(argv[2], set_one, &s)) {
        fprintf(stderr, "settings_record: a line the firmware would refuse\n");
        return 1;
    }
    calib_config_t cfg;
    calib_default_config(&cfg);
    if (!calib_plausible(&cfg, s.k_ppt_e3, s.pwm0, s.cal_settle_s)) {
        fprintf(stderr, "settings_record: calibration not plausible\n");
        return 1;
    }
    s.cal_valid = 1;
    uint8_t rec[SETTINGS_RECORD_SIZE];
    settings_encode(&s, 1, rec);
    FILE* out = fopen(argv[3], "wb");
    if (!out || fwrite(rec, 1, sizeof(rec), out) != sizeof(rec)) return 1;
    return fclose(out) != 0;
}
