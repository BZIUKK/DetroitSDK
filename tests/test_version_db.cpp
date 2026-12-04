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

  constexpr const char* kDemoSha256 =
      "99383373FEA7B8086375BC100E212DC66296FE2A6402125F4CEBDE2AF7198FCF";
  const TargetVersion* demo = FindTargetVersion(kDemoSha256);
  CHECK(demo != nullptr);
  if (demo != nullptr) {
    // The demo is a second, distinct entry; the default target stays retail.
    CHECK(demo != known);
    CHECK(demo->label != nullptr && demo->label[0] != '\0');
    CHECK(demo->sha256_hex != nullptr);
    CHECK_EQ(std::strlen(demo->sha256_hex), std::size_t{64});
    // Lookup is case-insensitive.
    CHECK(FindTargetVersion(
              "99383373fea7b8086375bc100e212dc66296fe2a6402125f4cebde2af7198fcf") == demo);
  }

  CHECK(FindTargetVersion(nullptr) == nullptr);
  CHECK(FindTargetVersion("0000000000000000000000000000000000000000000000000000000000000000") ==
        nullptr);
}
