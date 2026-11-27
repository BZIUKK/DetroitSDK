#include <cstddef>
#include <cstdint>

#include "check.h"
#include "seq_patch.h"
#include "tests.h"

void RunSeqPatchTests() {
  using namespace dbh;

  const std::uint8_t from[] = {0xDE, 0xAD, 0xBE, 0xEF};
  const std::uint8_t to[] = {0xCA, 0xFE, 0xBA, 0xBE};
  const std::size_t base = SeqPatchRuleCount();

  CHECK(SequenceAddPattern(from, to, sizeof(from), "unit-test"));
  CHECK_EQ(SeqPatchRuleCount(), base + 1);

  // A pattern and an offset rule are distinct entries in the same table.
  CHECK(SequenceAddOffset(0x1000, 0x20, from, to, sizeof(from), "unit-test"));
  CHECK_EQ(SeqPatchRuleCount(), base + 2);

  // Invalid rules are refused and do not change the table.
  CHECK(!SequenceAddPattern(nullptr, to, sizeof(from), "unit-test"));
  CHECK(!SequenceAddPattern(from, nullptr, sizeof(from), "unit-test"));
  CHECK(!SequenceAddPattern(from, to, 0, "unit-test"));
  CHECK(!SequenceAddPattern(from, to, kMaxSequenceRuleBytes + 1, "unit-test"));
  CHECK(!SequenceAddOffset(0, 0x20, from, to, sizeof(from), "unit-test"));
  CHECK(!SequenceAddOffset(0x10, 0x20, from, to, sizeof(from), "unit-test"));
  CHECK(!SequenceAddOffset(0x10, 0x10, from, to, sizeof(from), "unit-test"));
  CHECK_EQ(SeqPatchRuleCount(), base + 2);

  // Releasing one owner leaves every other owner's rules alone.
  CHECK(SequenceAddPattern(from, to, sizeof(from), "unit-test-other"));
  CHECK_EQ(SeqPatchRuleCount(), base + 3);
  CHECK_EQ(SequenceReleaseOwner("unit-test"), std::size_t{2});
  CHECK_EQ(SeqPatchRuleCount(), base + 1);
  CHECK_EQ(SequenceReleaseOwner("unit-test-other"), std::size_t{1});
  CHECK_EQ(SeqPatchRuleCount(), base);
  CHECK_EQ(SequenceReleaseOwner("unit-test"), std::size_t{0});

  // Ini rules are process-lifetime configuration and are never released.
  CHECK_EQ(SequenceReleaseOwner("ini"), std::size_t{0});
  CHECK_EQ(SequenceReleaseOwner(nullptr), std::size_t{0});
  CHECK_EQ(SequenceReleaseOwner(""), std::size_t{0});
}
