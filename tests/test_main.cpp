#include <cstdio>

#include "check.h"
#include "tests.h"

int main() {
  RunEventBusTests();
  RunConfigTests();
  RunSeqPatchTests();
  RunLuaChunkTests();
  RunScriptTraceTests();
  RunGameStateTests();
  RunProviderTests();
  RunProcessUtilTests();
  RunVersionDbTests();
  RunGuardTests();
  RunModMessageTests();
  RunUiSubstTests();
  RunUiEventsTests();
  RunSeqEventsTests();
  RunNavQueryTests();

  std::printf("%d check(s), %d failure(s)\n", dbh_test::g_checks, dbh_test::g_failures);
  return dbh_test::g_failures == 0 ? 0 : 1;
}
