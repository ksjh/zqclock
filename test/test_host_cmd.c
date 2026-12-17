#include "core/host_cmd.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

// "$<body>*hh" with the correct checksum
static const char *sentence(const char *body) {
  static char out[96];
  uint8_t sum = 0;
  for (const char *p = body; *p; p++)
    sum ^= (uint8_t)*p;
  snprintf(out, sizeof(out), "$%s*%02X", body, sum);
  return out;
}

int main(void) {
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
  // case matters
  CHECK(host_cmd_parse(sentence("ZQCMD,LOOP,manual"), &c));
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
  static const char *const bad_efc[] = {"ZQCMD,EFC,65536", "ZQCMD,EFC,-1",
                                        "ZQCMD,EFC,12a",   "ZQCMD,EFC,",
                                        "ZQCMD,EFC,1,2",   "ZQCMD,EFC,1234567"};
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
  // tokens are upper case, as issued
  CHECK(host_cmd_parse(sentence("ZQCMD,RESET,0a1f"), &c));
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

  // Confirmation tokens; a command as the parser returns it, with a token
  host_confirm_t k = {0};
  host_cmd_t recal = {.kind = HOST_CMD_RECAL}, reset = {.kind = HOST_CMD_RESET};
  uint16_t t = host_confirm_issue(&k, &recal, 0x12345678u, 1000);
  recal.token = t;
  CHECK(host_confirm_check(&k, &recal, 5000));
  // used up
  CHECK(!host_confirm_check(&k, &recal, 5001));
  recal.token = host_confirm_issue(&k, &recal, 0x12345678u, 2000);
  reset.token = recal.token;
  // for another command
  CHECK(!host_confirm_check(&k, &reset, 2100));
  // and the failed attempt used it up
  CHECK(!host_confirm_check(&k, &recal, 2200));
  reset.token =
      (uint16_t)(host_confirm_issue(&k, &reset, 0x12345678u, 3000) ^ 1u);
  // wrong token
  CHECK(!host_confirm_check(&k, &reset, 3100));
  reset.token = host_confirm_issue(&k, &reset, 0x12345678u, 4000);
  // too late
  CHECK(!host_confirm_check(&k, &reset, 4000 + HOST_CMD_CONFIRM_MS + 1));
  // across the ms wrap
  reset.token = host_confirm_issue(&k, &reset, 0x12345678u, 0xFFFFF000u);
  CHECK(host_confirm_check(&k, &reset, 0x00000100u));
  // Consecutive tokens differ, also when issued at the same time
  const uint16_t t1 = host_confirm_issue(&k, &recal, 7u, 100);
  const uint16_t t2 = host_confirm_issue(&k, &recal, 7u, 100);
  CHECK(t1 != t2);

  // CAL: values as sentence 97 reports them; the token is bound to them
  CHECK(host_cmd_parse(sentence("ZQCMD,CAL,1,-12.345,32768,40"), &c));
  CHECK_EQ_INT(c.kind, HOST_CMD_CAL);
  CHECK_EQ_INT(c.cal_format, 1);
  CHECK_EQ_INT(c.value, -12345);
  CHECK_EQ_INT(c.pwm0, 32768);
  CHECK_EQ_INT(c.settle_s, 40);
  CHECK(!c.has_token);
  {
    host_cmd_t ask = c;
    char line[80];
    const uint16_t tok = host_confirm_issue(&k, &ask, 99u, 500);
    snprintf(line, sizeof(line), "ZQCMD,CAL,1,-12.345,32768,40,%04X", tok);
    CHECK(host_cmd_parse(sentence(line), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_CAL);
    CHECK(c.has_token);
    // the token does not count
    CHECK_EQ_INT(c.args_hash, ask.args_hash);
    CHECK(host_confirm_check(&k, &c, 600));
    // Same token, other values: refused
    host_confirm_issue(&k, &ask, 99u, 700);
    const uint16_t tok2 = host_confirm_issue(&k, &ask, 98u, 700);
    snprintf(line, sizeof(line), "ZQCMD,CAL,1,-12.346,32768,40,%04X", tok2);
    CHECK(host_cmd_parse(sentence(line), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_CAL);
    CHECK(!host_confirm_check(&k, &c, 800));
  }
  // fewer decimals
  CHECK(host_cmd_parse(sentence("ZQCMD,CAL,1,10,0,20"), &c));
  CHECK_EQ_INT(c.value, 10000);
  CHECK(host_cmd_parse(sentence("ZQCMD,CAL,1,+0.5,0,20"), &c));
  CHECK_EQ_INT(c.value, 500);
  // largest that parses
  CHECK(host_cmd_parse(sentence("ZQCMD,CAL,1,999999.999,0,20"), &c));
  CHECK_EQ_INT(c.value, 999999999);
  static const char *const bad_cal[] = {
      // KT missing
      // 4 decimals
      // 7 digits
      // no digit before the point
      // none after it
      // PWM range
      // format missing
      // token of 5 digits
      // extra field
      "ZQCMD,CAL,1,12.345,32768",          "ZQCMD,CAL,1,12.3456,32768,20",
      "ZQCMD,CAL,1,1000000,32768,20",      "ZQCMD,CAL,1,.5,32768,20",
      "ZQCMD,CAL,1,5.,32768,20",           "ZQCMD,CAL,1,1.2.3,32768,20",
      "ZQCMD,CAL,1,12.345,65536,20",       "ZQCMD,CAL,,12.345,32768,20",
      "ZQCMD,CAL,1,12.345,32768,20,12345", "ZQCMD,CAL,1,12.345,32768,20,1A2B,1",
  };
  for (size_t i = 0; i < sizeof(bad_cal) / sizeof(bad_cal[0]); i++) {
    CHECK(host_cmd_parse(sentence(bad_cal[i]), &c));
    if (c.kind != HOST_CMD_INVALID) {
      fprintf(stderr, "accepted %s\n", bad_cal[i]);
      test_failures++;
    }
  }

  // SET: key and value are only checked for their form here
  CHECK(host_cmd_parse(sentence("ZQCMD,SET,TM,600"), &c));
  CHECK_EQ_INT(c.kind, HOST_CMD_SET);
  CHECK_EQ_STR(c.key, "TM");
  CHECK_EQ_STR(c.setting, "600");
  // value as 99 reports it
  CHECK(host_cmd_parse(sentence("ZQCMD,SET,DF,dd/mm/yy"), &c));
  CHECK_EQ_INT(c.kind, HOST_CMD_SET);
  CHECK_EQ_STR(c.setting, "dd/mm/yy");
  // unknown keys are settings_set()'s business
  CHECK(host_cmd_parse(sentence("ZQCMD,SET,XY,1"), &c));
  CHECK_EQ_INT(c.kind, HOST_CMD_SET);
  static const char *const bad_set[] = {
      // nothing
      // no value
      // empty value
      // empty key
      // key too long
      // value too long (13)
      // extra field
      "ZQCMD,SET",          "ZQCMD,SET,TM",      "ZQCMD,SET,TM,",
      "ZQCMD,SET,,600",     "ZQCMD,SET,TMX,600", "ZQCMD,SET,DF,1234567890123",
      "ZQCMD,SET,TM,600,1",
  };
  for (size_t i = 0; i < sizeof(bad_set) / sizeof(bad_set[0]); i++) {
    CHECK(host_cmd_parse(sentence(bad_set[i]), &c));
    CHECK_EQ_INT(c.kind, HOST_CMD_INVALID);
    CHECK_EQ_STR(c.err, "ARG");
    CHECK_EQ_STR(c.word, "SET");
  }
  // 12: the limit
  CHECK(host_cmd_parse(sentence("ZQCMD,SET,DF,123456789012"), &c));
  CHECK_EQ_INT(c.kind, HOST_CMD_SET);

  return TEST_RESULT();
}
