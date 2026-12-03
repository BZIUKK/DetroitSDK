#include <string>

#include "check.h"
#include "script_trace.h"
#include "tests.h"

void RunScriptTraceTests() {
  using namespace dbh;

  // Registration rejects owners that do not fit the fixed field, so unload can
  // always match the stored name exactly.
  const std::string long_owner(128, 'x');
  CHECK(!ScriptsAddReplace(long_owner.c_str(), "unit-test-match", "C:\\none.luac"));

  CHECK(ScriptsAddReplace("unit-test-script", "unit-test-match", "C:\\none.luac"));
  CHECK(SubstConfigured());
  ScriptsReleaseOwner("unit-test-script");
  CHECK(!SubstConfigured());

  // An empty owner (a call outside a mod) is stored as "<console>" and can be
  // released by the same empty name.
  CHECK(ScriptsAddReplace(nullptr, "unit-test-console", "C:\\none.luac"));
  CHECK(SubstConfigured());
  ScriptsReleaseOwner("");
  CHECK(!SubstConfigured());

  // Overlong match/path values are rejected rather than truncated.
  const std::string long_match(96, 'm');
  CHECK(!ScriptsAddReplace("unit-test-script", long_match.c_str(), "C:\\none.luac"));
  CHECK(!ScriptsAddReplace("unit-test-script", "match", nullptr));
}
