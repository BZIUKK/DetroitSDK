#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "dbh/plugin_api.h"
#include "guard.h"
#include "seq_events.h"
#include "tests.h"

// Sequence clip events with a fake clip resource laid out like the demo's
// (record dword 0 resident bit 29, clip object at record +0x30, clip name
// holder at clip +0x10, sequence at clip +0x1B8, its name holder at +0x10,
// string object at holder +0x20 whose first field is the char*): recognising
// StartMovie / StopMovie, the name reads (each link on its own), the movie id,
// truncation, and the rule that an unresolvable record is delivered unnamed.
// No game process is involved.

namespace {

struct FakeString {
  const char* chars;
};

struct FakeHolder {
  std::uint8_t bytes[0x28] = {};
  void Set(FakeString* s) { std::memcpy(bytes + dbh::kSeqHolderString, &s, sizeof(s)); }
};

struct FakeSequence {
  std::uint8_t bytes[0x18] = {};
  void SetName(FakeHolder* h) { std::memcpy(bytes + dbh::kSeqSequenceNameHolder, &h, sizeof(h)); }
};

struct FakeClip {
  std::uint8_t bytes[0x1C0] = {};
  void SetName(FakeHolder* h) { std::memcpy(bytes + dbh::kSeqClipNameHolder, &h, sizeof(h)); }
  void SetSequence(FakeSequence* s) { std::memcpy(bytes + dbh::kSeqClipSequence, &s, sizeof(s)); }
};

struct FakeRecord {
  std::uint8_t bytes[0x38] = {};
  void SetFlags(std::uint32_t f) { std::memcpy(bytes, &f, sizeof(f)); }
  void SetClip(FakeClip* c) { std::memcpy(bytes + dbh::kSeqRecordObject, &c, sizeof(c)); }
};

// A movie object: the handle passed to the feed is movie + 0xD0, holding the
// record pointer.
struct FakeMovie {
  std::uint8_t bytes[0xE0] = {};
  void SetRecord(FakeRecord* r) { std::memcpy(bytes + dbh::kSeqMovieHandleOffset, &r, sizeof(r)); }
  const void* Handle() const { return bytes + dbh::kSeqMovieHandleOffset; }
};

struct World {
  FakeString seq_str{"Detroit_TEST_sIntro"};
  FakeString clip_str{"Performance_capture"};
  FakeHolder seq_holder, clip_holder;
  FakeSequence seq;
  FakeClip clip;
  FakeRecord record;
  FakeMovie movie;

  World() {
    seq_holder.Set(&seq_str);
    clip_holder.Set(&clip_str);
    seq.SetName(&seq_holder);
    clip.SetName(&clip_holder);
    clip.SetSequence(&seq);
    record.SetFlags(dbh::kSeqRecordResidentBit | 0x1234u);
    record.SetClip(&clip);
    movie.SetRecord(&record);
  }
};

struct Seen {
  int calls = 0;
  std::uint32_t kind = 0;
  std::uint32_t struct_size = 0;
  std::uint32_t names_known = 9;
  std::uint64_t movie = 0;
  std::uint64_t sequence_number = 0;
  std::string sequence;
  std::string clip;
};

void Record(const DBH_SequenceEvent* ev, void* user) {
  auto* s = static_cast<Seen*>(user);
  ++s->calls;
  s->kind = ev->kind;
  s->struct_size = ev->struct_size;
  s->names_known = ev->names_known;
  s->movie = ev->movie;
  s->sequence_number = ev->sequence_number;
  s->sequence = ev->sequence;
  s->clip = ev->clip;
}

void Count(const DBH_SequenceEvent*, void* user) { ++static_cast<Seen*>(user)->calls; }

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void FaultingSubscriber(const DBH_SequenceEvent*, void*) {
  const std::uintptr_t zero = 0;
  *reinterpret_cast<volatile int*>(zero) = 1;
}

std::mutex g_shutdown_mutex;
std::condition_variable g_shutdown_cv;
bool g_shutdown_entered = false;
bool g_shutdown_release = false;

void BlockingSubscriber(const DBH_SequenceEvent*, void*) {
  std::unique_lock<std::mutex> lock(g_shutdown_mutex);
  g_shutdown_entered = true;
  g_shutdown_cv.notify_all();
  g_shutdown_cv.wait(lock, [] { return g_shutdown_release; });
}

}  // namespace

void RunSeqEventsTests() {
  using namespace dbh;
  using R = SeqEventsResult;

  // Subscription rules.
  Seen a, b;
  CHECK_EQ(SeqEventsSubscribe(nullptr, &a), 0);
  CHECK_EQ(SeqEventsSubscribe(&Record, &a), 1);
  CHECK_EQ(SeqEventsSubscribe(&Record, &a), 0);  // duplicate pair
  CHECK_EQ(SeqEventsSubscribe(&Record, &b), 1);  // same fn, other user
  CHECK_EQ(SeqEventsSubscriberCount(), std::size_t{2});
  CHECK_EQ(SeqEventsUnsubscribe(&Record, &b), 1);
  CHECK_EQ(SeqEventsUnsubscribe(&Record, &b), 0);
  CHECK_EQ(SeqEventsSubscriberCount(), std::size_t{1});

  World w;

  // Not installed: nothing is delivered.
  SeqEventsSetInstalled(false);
  CHECK(!SeqEventsAvailable());
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kIgnored);
  CHECK_EQ(a.calls, 0);
  SeqEventsSetInstalled(true);
  CHECK(SeqEventsAvailable());

  // Null arguments and other events are ignored, their memory never read.
  CHECK(SeqEventsObserve(nullptr, "StartMovie") == R::kIgnored);
  CHECK(SeqEventsObserve(w.movie.Handle(), nullptr) == R::kIgnored);
  CHECK(SeqEventsObserve(w.movie.Handle(), "ActionSuccess") == R::kIgnored);
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovieX") == R::kIgnored);
  CHECK(SeqEventsObserve(w.movie.Handle(), "Start") == R::kIgnored);
  CHECK(SeqEventsObserve(w.movie.Handle(), "StopMovieX") == R::kIgnored);
  CHECK(SeqEventsObserve(w.movie.Handle(), "Stop") == R::kIgnored);
  CHECK_EQ(a.calls, 0);

  // A start: both names, the movie object, the kind and a sequence number.
  const std::uint64_t delivered_before = SeqEventsDeliveredCount();
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kDelivered);
  CHECK_EQ(a.calls, 1);
  CHECK_EQ(a.kind, std::uint32_t{DBH_SEQUENCE_CLIP_START});
  CHECK_EQ(a.struct_size, static_cast<std::uint32_t>(sizeof(DBH_SequenceEvent)));
  CHECK_EQ(a.names_known, std::uint32_t{1});
  CHECK(a.sequence == "Detroit_TEST_sIntro");
  CHECK(a.clip == "Performance_capture");
  CHECK_EQ(a.movie, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(w.movie.bytes)));
  CHECK_EQ(SeqEventsDeliveredCount(), delivered_before + 1);
  const std::uint64_t first_number = a.sequence_number;
  CHECK(first_number != 0);

  // A stop of the same clip pairs by movie and numbers on.
  CHECK(SeqEventsObserve(w.movie.Handle(), "StopMovie") == R::kDelivered);
  CHECK_EQ(a.kind, std::uint32_t{DBH_SEQUENCE_CLIP_STOP});
  CHECK_EQ(a.movie, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(w.movie.bytes)));
  CHECK_EQ(a.sequence_number, first_number + 1);
  CHECK(a.clip == "Performance_capture");

  // Each link of the chain on its own: when it is missing the event is still
  // delivered, unnamed, and counted.
  const std::uint64_t unnamed_before = SeqEventsUnnamedCount();
  int unnamed_cases = 0;
  auto expect_unnamed = [&](const char* what) {
    a = Seen{};
    CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kDelivered);
    CHECK_EQ(a.calls, 1);
    CHECK_EQ(a.names_known, std::uint32_t{0});
    CHECK(a.sequence.empty());
    CHECK(a.clip.empty());
    ++unnamed_cases;
    (void)what;
  };

  // Not resident: the clip pointer is there but must not be used.
  w.record.SetFlags(0x1234u);
  expect_unnamed("resident bit clear");
  w.record.SetFlags(kSeqRecordResidentBit);

  w.record.SetClip(nullptr);
  expect_unnamed("no clip object");
  w.record.SetClip(&w.clip);

  w.clip.SetName(nullptr);
  expect_unnamed("no clip name holder");
  w.clip.SetName(&w.clip_holder);

  w.clip_holder.Set(nullptr);
  expect_unnamed("no clip string");
  w.clip_holder.Set(&w.clip_str);

  FakeString empty{""};
  w.clip_holder.Set(&empty);
  expect_unnamed("empty clip name");
  w.clip_holder.Set(&w.clip_str);

  FakeString null_chars{nullptr};
  w.seq_holder.Set(&null_chars);
  expect_unnamed("null sequence chars");
  w.seq_holder.Set(&w.seq_str);

  w.clip.SetSequence(nullptr);
  expect_unnamed("no sequence");
  w.clip.SetSequence(&w.seq);

  w.seq.SetName(nullptr);
  expect_unnamed("no sequence name holder");
  w.seq.SetName(&w.seq_holder);

  FakeMovie no_record;  // handle holds a null record
  a = Seen{};
  CHECK(SeqEventsObserve(no_record.Handle(), "StopMovie") == R::kDelivered);
  CHECK_EQ(a.names_known, std::uint32_t{0});
  ++unnamed_cases;
  CHECK_EQ(SeqEventsUnnamedCount(), unnamed_before + unnamed_cases);

  // Restored chain reads again (the guard against a stale buffer).
  a = Seen{};
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kDelivered);
  CHECK_EQ(a.names_known, std::uint32_t{1});
  CHECK(a.sequence == "Detroit_TEST_sIntro");

  // Long names are truncated to the fixed arrays, NUL-terminated.
  const std::string long_seq(400, 's');
  const std::string long_clip(200, 'c');
  FakeString ls{long_seq.c_str()}, lc{long_clip.c_str()};
  w.seq_holder.Set(&ls);
  w.clip_holder.Set(&lc);
  a = Seen{};
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kDelivered);
  CHECK_EQ(a.names_known, std::uint32_t{1});
  CHECK_EQ(a.sequence.size(), std::size_t{DBH_SEQUENCE_NAME_MAX - 1});
  CHECK_EQ(a.clip.size(), std::size_t{DBH_SEQUENCE_CLIP_NAME_MAX - 1});
  w.seq_holder.Set(&w.seq_str);
  w.clip_holder.Set(&w.clip_str);

  // The read leaves the resource untouched.
  std::uint8_t record_before[sizeof(w.record.bytes)];
  std::memcpy(record_before, w.record.bytes, sizeof(record_before));
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kDelivered);
  CHECK(std::memcmp(record_before, w.record.bytes, sizeof(record_before)) == 0);

  // Several subscribers all run, in registration order.
  Seen c;
  CHECK_EQ(SeqEventsSubscribe(&Count, &c), 1);
  const int a_before = a.calls;
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kDelivered);
  CHECK_EQ(a.calls, a_before + 1);
  CHECK_EQ(c.calls, 1);
  CHECK_EQ(SeqEventsUnsubscribe(&Count, &c), 1);

  // With no subscriber left, a start is ignored outright.
  CHECK_EQ(SeqEventsUnsubscribe(&Record, &a), 1);
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kIgnored);

  const bool guard_was_enabled = GuardEnabled();
  const bool guard = GuardInstall();
  CHECK(guard);
  if (guard) {
    GuardSetEnabled(true);

    // A faulting subscriber is abandoned under the guard; later ones skipped.
    Seen after;
    CHECK_EQ(SeqEventsSubscribe(&FaultingSubscriber, nullptr), 1);
    CHECK_EQ(SeqEventsSubscribe(&Count, &after), 1);
    CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kFaulted);
    CHECK_EQ(after.calls, 0);
    CHECK_EQ(SeqEventsUnsubscribe(&FaultingSubscriber, nullptr), 1);

    // A record pointer into unmapped memory faults the read, not the game:
    // the event is still delivered, unnamed.
    FakeMovie bad;
    FakeRecord* const wild = reinterpret_cast<FakeRecord*>(std::uintptr_t{0x10});
    bad.SetRecord(wild);
    Seen d;
    CHECK_EQ(SeqEventsSubscribe(&Record, &d), 1);
    CHECK(SeqEventsObserve(bad.Handle(), "StartMovie") == R::kFaulted);
    CHECK_EQ(d.calls, 1);
    CHECK_EQ(d.names_known, std::uint32_t{0});
    CHECK(d.sequence.empty());

    // A fault after the clip name was copied (the sequence pointer is wild)
    // must not leave the half-read name in the delivered event.
    w.clip.SetSequence(reinterpret_cast<FakeSequence*>(std::uintptr_t{0x10}));
    d = Seen{};
    CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kFaulted);
    CHECK_EQ(d.calls, 1);
    CHECK_EQ(d.names_known, std::uint32_t{0});
    CHECK(d.clip.empty());
    CHECK(d.sequence.empty());
    w.clip.SetSequence(&w.seq);
    CHECK_EQ(SeqEventsUnsubscribe(&Record, &d), 1);
    CHECK_EQ(SeqEventsUnsubscribe(&Count, &after), 1);
    GuardSetEnabled(guard_was_enabled);
  }

  // Table capacity.
  std::vector<Seen> many(kSeqEventsMaxSubscribers + 1);
  for (std::size_t i = 0; i < kSeqEventsMaxSubscribers; ++i) {
    CHECK_EQ(SeqEventsSubscribe(&Count, &many[i]), 1);
  }
  CHECK_EQ(SeqEventsSubscribe(&Count, &many[kSeqEventsMaxSubscribers]), 0);
  for (std::size_t i = 0; i < kSeqEventsMaxSubscribers; ++i) {
    CHECK_EQ(SeqEventsUnsubscribe(&Count, &many[i]), 1);
  }
  CHECK_EQ(SeqEventsSubscriberCount(), std::size_t{0});

  // Shutdown drains an in-flight subscriber before returning, then disables the
  // module and clears the table.
  {
    std::lock_guard<std::mutex> lock(g_shutdown_mutex);
    g_shutdown_entered = false;
    g_shutdown_release = false;
  }
  CHECK_EQ(SeqEventsSubscribe(&BlockingSubscriber, nullptr), 1);
  std::atomic<int> observe_result{-1};
  std::thread publisher([&] {
    observe_result.store(static_cast<int>(SeqEventsObserve(w.movie.Handle(), "StartMovie")));
  });
  {
    std::unique_lock<std::mutex> lock(g_shutdown_mutex);
    g_shutdown_cv.wait(lock, [] { return g_shutdown_entered; });
  }
  std::atomic<bool> shutdown_returned{false};
  std::thread shutdown([&] {
    SeqEventsBeginShutdown();
    shutdown_returned.store(true);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(!shutdown_returned.load());
  {
    std::lock_guard<std::mutex> lock(g_shutdown_mutex);
    g_shutdown_release = true;
  }
  g_shutdown_cv.notify_all();
  publisher.join();
  shutdown.join();
  CHECK(shutdown_returned.load());
  CHECK_EQ(observe_result.load(), static_cast<int>(R::kDelivered));
  CHECK(!SeqEventsAvailable());
  CHECK_EQ(SeqEventsSubscriberCount(), std::size_t{0});
  CHECK_EQ(SeqEventsSubscribe(&Count, nullptr), 0);
  CHECK(SeqEventsObserve(w.movie.Handle(), "StartMovie") == R::kIgnored);

  // Leave the module unavailable for any later test.
  SeqEventsSetInstalled(false);
}
