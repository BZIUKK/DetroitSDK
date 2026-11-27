#include <cstring>

#include "check.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"
#include "tests.h"

void RunVersionDbTests() {
  using namespace dbhsdk;

  const TargetVersion* known = KnownTargetVersion();
  CHECK(known != nullptr);
  if (known != nullptr) {
    CHECK(known->label != nullptr && known->label[0] != '\0');
    CHECK(known->sha256_hex != nullptr);
    CHECK_EQ(std::strlen(known->sha256_hex), std::size_t{64});
    // Lookup by the primary key must return the same entry.
    CHECK(FindTargetVersion(known->sha256_hex) == known);
  }

  CHECK(FindTargetVersion(nullptr) == nullptr);
  CHECK(FindTargetVersion("0000000000000000000000000000000000000000000000000000000000000000") ==
        nullptr);
}
