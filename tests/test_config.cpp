#include <windows.h>

#include <cstring>

#include "check.h"
#include "config.h"
#include "tests.h"

namespace {

void SetEnv(const char* name, const char* value) {
  SetEnvironmentVariableA(name, value);
}

}  // namespace

void RunConfigTests() {
  using namespace dbh;
  char buf[32];

  // Environment overrides win, and an unset variable falls through to the ini /
  // default. Unique names keep the checks independent of any local DBHook.ini.
  SetEnv("DBH_TEST_CFG_STR", "hello");
  CHECK(ConfigGet("test_cfg_str", "DBH_TEST_CFG_STR", buf, sizeof(buf)));
  CHECK(std::strcmp(buf, "hello") == 0);
  SetEnv("DBH_TEST_CFG_STR", nullptr);
  CHECK(!ConfigGet("test_cfg_str", "DBH_TEST_CFG_STR", buf, sizeof(buf)));

  // Boolean parsing: only a leading 0/f/F/n/N is false.
  const char* falsy[] = {"0", "false", "F", "no", "N"};
  for (const char* value : falsy) {
    SetEnv("DBH_TEST_CFG_BOOL", value);
    CHECK(!ConfigGetBool("test_cfg_bool", "DBH_TEST_CFG_BOOL", true));
  }
  const char* truthy[] = {"1", "true", "yes", "on"};
  for (const char* value : truthy) {
    SetEnv("DBH_TEST_CFG_BOOL", value);
    CHECK(ConfigGetBool("test_cfg_bool", "DBH_TEST_CFG_BOOL", false));
  }
  SetEnv("DBH_TEST_CFG_BOOL", nullptr);
  CHECK(ConfigGetBool("test_cfg_bool", "DBH_TEST_CFG_BOOL", true));
  CHECK(!ConfigGetBool("test_cfg_bool", "DBH_TEST_CFG_BOOL", false));

  // Integer parsing: decimal, 0x hex, clamping, and non-numeric fallback.
  SetEnv("DBH_TEST_CFG_INT", "0x20");
  CHECK_EQ(ConfigGetInt("test_cfg_int", "DBH_TEST_CFG_INT", 0, 0, 255), 32);
  SetEnv("DBH_TEST_CFG_INT", "999");
  CHECK_EQ(ConfigGetInt("test_cfg_int", "DBH_TEST_CFG_INT", 0, 0, 100), 100);
  SetEnv("DBH_TEST_CFG_INT", "-5");
  CHECK_EQ(ConfigGetInt("test_cfg_int", "DBH_TEST_CFG_INT", 0, 0, 100), 0);
  SetEnv("DBH_TEST_CFG_INT", "not-a-number");
  CHECK_EQ(ConfigGetInt("test_cfg_int", "DBH_TEST_CFG_INT", 7, 0, 100), 7);
  SetEnv("DBH_TEST_CFG_INT", "123abc");
  CHECK_EQ(ConfigGetInt("test_cfg_int", "DBH_TEST_CFG_INT", 7, 0, 100), 7);
  SetEnv("DBH_TEST_CFG_INT", nullptr);
  CHECK_EQ(ConfigGetInt("test_cfg_int", "DBH_TEST_CFG_INT", 7, 0, 100), 7);

  // A value that does not fit is rejected and leaves an empty string.
  SetEnv("DBH_TEST_CFG_LONG", "abcdef");
  CHECK(!ConfigGet("test_cfg_long", "DBH_TEST_CFG_LONG", buf, 4));
  CHECK_EQ(buf[0], '\0');
  SetEnv("DBH_TEST_CFG_LONG", nullptr);

  // Null/zero-sized outputs are rejected rather than written.
  CHECK(!ConfigGet("test_cfg_str", "DBH_TEST_CFG_STR", nullptr, 16));
  CHECK(!ConfigGet("test_cfg_str", "DBH_TEST_CFG_STR", buf, 0));
}
