#include "core/host_cmd.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

// "$<body>*hh" with the correct checksum
static const char* sentence(const char* body)
{
    static char out[96];
    uint8_t     sum = 0;
    for (const char* p = body; *p; p++) sum ^= (uint8_t)*p;
    snprintf(out, sizeof(out), "$%s*%02X", body, sum);
    return out;
}

int main(void)
{
    host_cmd_t c;

    // Framing: not a sentence, or not ours -> ignored
    CHECK(!host_cmd_parse("ZQCMD,LOOP,AUTO", &c));
    CHECK(!host_cmd_parse(sentence("GPGGA,1"), &c));
    // Wrong checksum: answered with ERR=CHECKSUM
    CHECK(host_cmd_parse("$ZQCMD,LOOP,AUTO*00", &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_INVALID);
    CHECK_EQ_STR(c.err, "CHECKSUM");

    CHECK(host_cmd_parse(sentence("ZQCMD,LOOP,MANUAL"), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_LOOP);
    CHECK_EQ_INT(c.value, 1);
    CHECK_EQ_STR(c.word, "LOOP");
    CHECK(host_cmd_parse(sentence("ZQCMD,LOOP,AUTO"), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_LOOP);
    CHECK_EQ_INT(c.value, 0);
    CHECK(host_cmd_parse(sentence("ZQCMD,LOOP,manual"), &c)); // case matters
    CHECK_EQ_STR(c.err, "ARG");
    CHECK(host_cmd_parse(sentence("ZQCMD,LOOP"), &c));
    CHECK_EQ_STR(c.err, "ARG");

    CHECK(host_cmd_parse(sentence("ZQCMD,EFC,32768"), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_EFC);
    CHECK_EQ_INT(c.value, 32768);
    CHECK(host_cmd_parse(sentence("ZQCMD,EFC,0"), &c));
    CHECK_EQ_INT(c.value, 0);
    CHECK(host_cmd_parse(sentence("ZQCMD,EFC,65535"), &c));
    CHECK_EQ_INT(c.value, 65535);
    static const char* const bad_efc[] = { "ZQCMD,EFC,65536", "ZQCMD,EFC,-1", "ZQCMD,EFC,12a", "ZQCMD,EFC,",
                                           "ZQCMD,EFC,1,2", "ZQCMD,EFC,1234567" };
    for (unsigned i = 0; i < sizeof(bad_efc) / sizeof(bad_efc[0]); i++) {
        CHECK(host_cmd_parse(sentence(bad_efc[i]), &c));
        CHECK_EQ_INT(c.kind, HOST_CMD_INVALID);
        CHECK_EQ_STR(c.err, "ARG");
    }

    CHECK(host_cmd_parse(sentence("ZQCMD,RECAL"), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_RECAL);
    CHECK(!c.has_token);
    CHECK(host_cmd_parse(sentence("ZQCMD,RESET,0A1F"), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_RESET);
    CHECK(c.has_token);
    CHECK_EQ_INT(c.token, 0x0A1F);
    CHECK(host_cmd_parse(sentence("ZQCMD,RESET,0a1f"), &c)); // tokens are upper case, as issued
    CHECK_EQ_STR(c.err, "ARG");
    CHECK(host_cmd_parse(sentence("ZQCMD,RESET,A1F"), &c));
    CHECK_EQ_STR(c.err, "ARG");

    CHECK(host_cmd_parse(sentence("ZQCMD,FOO"), &c));
    CHECK_EQ_STR(c.err, "UNKNOWN");
    CHECK_EQ_STR(c.word, "FOO");
    // The echoed word is cut to 8 characters and reduced to A-Z
    CHECK(host_cmd_parse(sentence("ZQCMD,Abc;=xyzLONGWORD"), &c));
    CHECK_EQ_STR(c.word, "A???????");
    CHECK(host_cmd_parse(sentence("ZQCMD"), &c));
    CHECK_EQ_STR(c.err, "UNKNOWN");
    CHECK_EQ_STR(c.word, "");

    // Confirmation tokens
    host_confirm_t k = { 0 };
    uint16_t       t = host_confirm_issue(&k, HOST_CMD_RECAL, 0x12345678u, 1000);
    CHECK(host_confirm_check(&k, HOST_CMD_RECAL, t, 5000));
    CHECK(!host_confirm_check(&k, HOST_CMD_RECAL, t, 5001)); // used up
    t = host_confirm_issue(&k, HOST_CMD_RECAL, 0x12345678u, 2000);
    CHECK(!host_confirm_check(&k, HOST_CMD_RESET, t, 2100)); // for another command
    CHECK(!host_confirm_check(&k, HOST_CMD_RECAL, t, 2200)); // and the failed attempt used it up
    t = host_confirm_issue(&k, HOST_CMD_RESET, 0x12345678u, 3000);
    CHECK(!host_confirm_check(&k, HOST_CMD_RESET, (uint16_t)(t ^ 1u), 3100)); // wrong token
    t = host_confirm_issue(&k, HOST_CMD_RESET, 0x12345678u, 4000);
    CHECK(!host_confirm_check(&k, HOST_CMD_RESET, t, 4000 + HOST_CMD_CONFIRM_MS + 1)); // too late
    t = host_confirm_issue(&k, HOST_CMD_RESET, 0x12345678u, 0xFFFFF000u); // across the ms wrap
    CHECK(host_confirm_check(&k, HOST_CMD_RESET, t, 0x00000100u));
    // Consecutive tokens differ, also when issued at the same time
    const uint16_t t1 = host_confirm_issue(&k, HOST_CMD_RECAL, 7u, 100);
    const uint16_t t2 = host_confirm_issue(&k, HOST_CMD_RECAL, 7u, 100);
    CHECK(t1 != t2);

    // SET: key and value are only checked for their form here
    CHECK(host_cmd_parse(sentence("ZQCMD,SET,TM,600"), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_SET);
    CHECK_EQ_STR(c.key, "TM");
    CHECK_EQ_STR(c.setting, "600");
    CHECK(host_cmd_parse(sentence("ZQCMD,SET,DF,dd/mm/yy"), &c)); // value as 99 reports it
    CHECK_EQ_INT(c.kind, HOST_CMD_SET);
    CHECK_EQ_STR(c.setting, "dd/mm/yy");
    CHECK(host_cmd_parse(sentence("ZQCMD,SET,XY,1"), &c)); // unknown keys are settings_set()'s business
    CHECK_EQ_INT(c.kind, HOST_CMD_SET);
    static const char* const bad_set[] = {
        "ZQCMD,SET",                  // nothing
        "ZQCMD,SET,TM",               // no value
        "ZQCMD,SET,TM,",              // empty value
        "ZQCMD,SET,,600",             // empty key
        "ZQCMD,SET,TMX,600",          // key too long
        "ZQCMD,SET,DF,1234567890123", // value too long (13)
        "ZQCMD,SET,TM,600,1",         // extra field
    };
    for (size_t i = 0; i < sizeof(bad_set) / sizeof(bad_set[0]); i++) {
        CHECK(host_cmd_parse(sentence(bad_set[i]), &c));
        CHECK_EQ_INT(c.kind, HOST_CMD_INVALID);
        CHECK_EQ_STR(c.err, "ARG");
        CHECK_EQ_STR(c.word, "SET");
    }
    CHECK(host_cmd_parse(sentence("ZQCMD,SET,DF,123456789012"), &c)); // 12: the limit
    CHECK_EQ_INT(c.kind, HOST_CMD_SET);

    return TEST_RESULT();
}
