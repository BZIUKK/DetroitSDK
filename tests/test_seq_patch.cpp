#include <cstddef>
#include <cstdint>
#include <string>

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

  // Owner names must fit the 128-byte field; an overlong name is refused rather
  // than truncated, so its rules can always be released by exact match.
  const std::string max_owner(127, 'a');
  CHECK(SequenceAddPattern(from, to, sizeof(from), max_owner.c_str()));
  CHECK_EQ(SeqPatchRuleCount(), base + 3);
  CHECK_EQ(SequenceReleaseOwner(max_owner.c_str()), std::size_t{1});
  CHECK_EQ(SeqPatchRuleCount(), base + 2);
  const std::string too_long_owner(128, 'b');
  CHECK(!SequenceAddPattern(from, to, sizeof(from), too_long_owner.c_str()));
  CHECK_EQ(SeqPatchRuleCount(), base + 2);

  // Calls outside a mod pass an empty owner; it maps to the reserved
  // "<console>" owner and can be released by the same empty name.
  CHECK(SequenceAddPattern(from, to, sizeof(from), nullptr));
  CHECK_EQ(SeqPatchRuleCount(), base + 3);
  CHECK_EQ(SequenceReleaseOwner(""), std::size_t{1});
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
