#include <cstddef>
#include <cstdint>
#include <cstring>

#include "check.h"
#include "provider.h"
#include "tests.h"

void RunProviderTests() {
  using namespace dbh;
  ProviderShutdown();
  ProviderInit();

  // Nothing is publishable yet in the unit-test stubs (no runtime anchor, no
  // audio hook, no Lua bridge, no validated language).
  CHECK_EQ(ProviderCapabilities(), 0u);

  // Invalid requests are rejected before a slot is consumed.
  CHECK_EQ(ProviderVarsRequest(DBH_VAR_SCOPE_GLOBAL, DBH_VAR_TYPE_INT, nullptr, nullptr),
           0u);
  CHECK_EQ(ProviderVarsRequest(DBH_VAR_SCOPE_GLOBAL, 99, "x", nullptr), 0u);
  CHECK_EQ(ProviderVarsRequest(DBH_VAR_SCOPE_GLOBAL, DBH_VAR_TYPE_INT, "", nullptr), 0u);
  CHECK(!ProviderHasPendingRequests());

  const std::uint32_t id =
      ProviderVarsRequest(DBH_VAR_SCOPE_GLOBAL, DBH_VAR_TYPE_INT, "iControllerType", nullptr);
  CHECK(id != 0);
  CHECK(ProviderHasPendingRequests());

  DBH_VarValue v{};
  v.struct_size = sizeof(v);
  CHECK_EQ(ProviderVarsResult(id, &v), static_cast<int>(DBH_PROVIDER_UNAVAILABLE));

  PendingRequest req{};
  CHECK(ProviderNextRequest(&req));
  CHECK_EQ(req.id, id);
  CHECK_EQ(req.scope, static_cast<std::uint32_t>(DBH_VAR_SCOPE_GLOBAL));
  CHECK_EQ(req.type, static_cast<std::uint32_t>(DBH_VAR_TYPE_INT));
  CHECK(std::strcmp(req.name, "iControllerType") == 0);
  // A claimed request is not handed out twice.
  PendingRequest again{};
  CHECK(!ProviderNextRequest(&again));

  ProviderCompleteRequest(id, DBH_VAR_STATUS_OK, "2");
  CHECK(!ProviderHasPendingRequests());
  CHECK_EQ(ProviderVarsResult(id, &v), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(v.int_value, 2LL);
  CHECK_EQ(v.type, static_cast<std::uint32_t>(DBH_VAR_TYPE_INT));
  CHECK_EQ(v.status, static_cast<std::uint32_t>(DBH_VAR_STATUS_OK));

  // The controller probe caches the completed global read.
  std::int32_t controller = -1;
  CHECK_EQ(ProviderControllerType(&controller), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(controller, 2);
  CHECK((ProviderCapabilities() & DBH_CAP_CONTROLLER) != 0);

  ProviderVarsCancel(id);
  CHECK_EQ(ProviderVarsResult(id, &v), static_cast<int>(DBH_PROVIDER_INVALID));

  // A request that is never serviced expires after the bounded timeout and
  // leaves an unavailable result rather than a permanently pending slot.
  const std::uint32_t late =
      ProviderVarsRequest(DBH_VAR_SCOPE_GLOBAL, DBH_VAR_TYPE_BOOL, "late", nullptr);
  CHECK(late != 0);
  CHECK(ProviderHasPendingRequests());
  ProviderOnFrame(601);
  CHECK(!ProviderHasPendingRequests());
  DBH_VarValue lv{};
  lv.struct_size = sizeof(lv);
  CHECK_EQ(ProviderVarsResult(late, &lv), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(lv.status, static_cast<std::uint32_t>(DBH_VAR_STATUS_UNAVAILABLE));
  ProviderVarsCancel(late);

  // Object-scope float request: holder is carried through and the text result is
  // parsed back into float_value.
  const std::uint32_t fid =
      ProviderVarsRequest(DBH_VAR_SCOPE_OBJECT, DBH_VAR_TYPE_FLOAT, "abc", "GO_x");
  CHECK(fid != 0);
  PendingRequest freq{};
  CHECK(ProviderNextRequest(&freq));
  CHECK_EQ(freq.scope, static_cast<std::uint32_t>(DBH_VAR_SCOPE_OBJECT));
  CHECK(std::strcmp(freq.name, "abc") == 0);
  CHECK(std::strcmp(freq.holder, "GO_x") == 0);
  ProviderCompleteRequest(fid, DBH_VAR_STATUS_OK, "1.5");
  DBH_VarValue fv{};
  fv.struct_size = sizeof(fv);
  CHECK_EQ(ProviderVarsResult(fid, &fv), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(fv.float_value, 1.5);
  ProviderVarsCancel(fid);

  // A request id that was never issued is invalid, not pending.
  CHECK_EQ(ProviderVarsResult(9999, &v), static_cast<int>(DBH_PROVIDER_INVALID));

  // Language snapshots come from the live GameManager getters. A valid update
  // publishes the capability; an unchanged value does not bump the generation,
  // and an invalid sample is ignored while the last valid snapshot survives.
  ProviderShutdown();
  ProviderInit();
  DBH_LanguageInfo lang{};
  lang.struct_size = sizeof(lang);
  CHECK_EQ(ProviderLanguageInfo(&lang), static_cast<int>(DBH_PROVIDER_UNAVAILABLE));

  ProviderLanguageUpdate(1, 12, 1);
  CHECK_EQ(ProviderLanguageInfo(&lang), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(lang.gui, 1);
  CHECK_EQ(lang.audio, 12);
  CHECK_EQ(lang.subtitle, 1);
  CHECK_EQ(lang.generation, 1u);
  CHECK_EQ(lang.struct_size, static_cast<std::uint32_t>(sizeof(DBH_LanguageInfo)));
  CHECK((ProviderCapabilities() & DBH_CAP_LANGUAGE) != 0);

  ProviderLanguageUpdate(1, 12, 1);
  CHECK_EQ(ProviderLanguageInfo(&lang), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(lang.generation, 1u);

  ProviderLanguageUpdate(1, 13, 1);
  CHECK_EQ(ProviderLanguageInfo(&lang), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(lang.audio, 13);
  CHECK_EQ(lang.generation, 2u);

  // 0 is a real language index, not an "uninitialised" sentinel.
  ProviderLanguageUpdate(0, 0, 0);
  CHECK_EQ(ProviderLanguageInfo(&lang), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(lang.gui, 0);
  CHECK_EQ(lang.audio, 0);
  CHECK_EQ(lang.subtitle, 0);
  CHECK_EQ(lang.generation, 3u);

  ProviderLanguageUpdate(-1, -1, -1);
  CHECK_EQ(ProviderLanguageInfo(&lang), static_cast<int>(DBH_PROVIDER_OK));
  CHECK_EQ(lang.gui, 0);
  CHECK_EQ(lang.audio, 0);
  CHECK_EQ(lang.generation, 3u);

  DBH_LanguageInfo bad{};
  bad.struct_size = 4;
  CHECK_EQ(ProviderLanguageInfo(&bad), static_cast<int>(DBH_PROVIDER_INVALID));

  ProviderShutdown();
  CHECK_EQ(ProviderLanguageInfo(&lang), static_cast<int>(DBH_PROVIDER_UNAVAILABLE));
  CHECK(!ProviderHasPendingRequests());
}
