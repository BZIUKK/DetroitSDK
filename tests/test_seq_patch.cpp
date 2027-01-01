#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "check.h"
#include "seq_patch.h"
#include "tests.h"

namespace {
void FakeSeqHandler(void*, void*) {}

// The engine's read: fills dst (here with zeros) and advances the cursor.
void FakeRead(void* stream, void* dst, unsigned n) {
  std::uint32_t pos = 0;
  std::memcpy(&pos, static_cast<std::uint8_t*>(stream) + 0x28, sizeof(pos));
  std::memset(dst, 0, n);
  pos += n;
  std::memcpy(static_cast<std::uint8_t*>(stream) + 0x28, &pos, sizeof(pos));
}
}  // namespace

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

  // A malformed producer/consumer window (fill-pos larger than the ring) must
  // be clamped to the ring capacity before offset rules are applied. The rule
  // starts at logical offset 8, outside [0, 8), so it must not alias ring[0].
  struct FakeStream {
    std::uint8_t bytes[0x38] = {};
  } stream;
  struct FakePeer {
    std::uint8_t bytes[0x30] = {};
  } peer;
  std::uint8_t ring[8] = {0xDE, 0xAD, 0, 0, 0, 0, 0, 0};
  const std::uint32_t total = 100, count = 8, pos = 0, fill = 16;
  const std::uintptr_t ring_addr = reinterpret_cast<std::uintptr_t>(ring);
  const std::uintptr_t peer_addr = reinterpret_cast<std::uintptr_t>(&peer);
  std::memcpy(stream.bytes + 0x00, &total, sizeof(total));
  std::memcpy(stream.bytes + 0x18, &ring_addr, sizeof(ring_addr));
  std::memcpy(stream.bytes + 0x24, &count, sizeof(count));
  std::memcpy(stream.bytes + 0x28, &pos, sizeof(pos));
  std::memcpy(stream.bytes + 0x30, &peer_addr, sizeof(peer_addr));
  std::memcpy(peer.bytes + 0x28, &fill, sizeof(fill));
  const std::uint8_t ring_from[] = {0xDE, 0xAD};
  const std::uint8_t ring_to[] = {0xCA, 0xFE};
  CHECK(SequenceAddOffset(total, 8, ring_from, ring_to, sizeof(ring_from), "ring-clamp"));
  void** const trampoline = SeqPatchTrampolineSlot();
  void* const saved_trampoline = *trampoline;
  *trampoline = reinterpret_cast<void*>(&FakeSeqHandler);
  SeqPatchDetourBody(&stream, nullptr);
  CHECK_EQ(ring[0], std::uint8_t{0xDE});
  CHECK_EQ(ring[1], std::uint8_t{0xAD});
  CHECK_EQ(SequenceReleaseOwner("ring-clamp"), std::size_t{1});
  *trampoline = saved_trampoline;

  // The read path with many rules across many streams, in
  // small reads: only the named stream changes, at the ruled offsets, and
  // overlapping rules apply in registration order.
  FakeStream reader;
  const std::uint32_t big = 4096;
  std::memcpy(reader.bytes + 0x00, &big, sizeof(big));
  for (std::uint32_t i = 0; i < 100; ++i) {
    const std::uint8_t a = 0, b = static_cast<std::uint8_t>(i + 1);
    CHECK(SequenceAddOffset(big, i * 40 + 3, &a, &b, 1, "many"));
    // Streams on both sides of the one read, so its run is not the first.
    CHECK(SequenceAddOffset(i < 50 ? big - 50 + i : big - 49 + i, 0, &a, &b, 1, "many"));
  }
  const std::uint8_t one = 1, seven = 7;
  CHECK(SequenceAddOffset(big, 3, &one, &seven, 1, "many"));
  void** const read_slot = SeqReadTrampolineSlot();
  void* const saved_read = *read_slot;
  *read_slot = reinterpret_cast<void*>(&FakeRead);
  std::uint8_t out[4096];
  for (std::uint32_t at = 0; at < big; at += 4) SeqReadDetourBody(&reader, out + at, 4);
  std::size_t wrong = 0;
  for (std::uint32_t i = 0; i < big; ++i) {
    const bool ruled = i % 40 == 3 && i / 40 < 100;
    const std::uint8_t want = !ruled ? 0 : i == 3 ? 7 : static_cast<std::uint8_t>(i / 40 + 1);
    if (out[i] != want) ++wrong;
  }
  CHECK_EQ(wrong, std::size_t{0});
  const std::uint32_t other = 5000, start = 0;
  std::memcpy(reader.bytes + 0x00, &other, sizeof(other));
  std::memcpy(reader.bytes + 0x28, &start, sizeof(start));
  SeqReadDetourBody(&reader, out, 64);
  CHECK_EQ(out[3], std::uint8_t{0});
  *read_slot = saved_read;
  CHECK_EQ(SequenceReleaseOwner("many"), std::size_t{201});

  // The table refuses the rule past its limit.
  while (SeqPatchRuleCount() < kMaxSequenceRules) {
    if (!SequenceAddOffset(100, 0, from, to, sizeof(from), "fill")) break;
  }
  CHECK_EQ(SeqPatchRuleCount(), kMaxSequenceRules);
  CHECK(!SequenceAddOffset(100, 0, from, to, sizeof(from), "fill"));
  SequenceReleaseOwner("fill");
  CHECK_EQ(SeqPatchRuleCount(), base);
}
