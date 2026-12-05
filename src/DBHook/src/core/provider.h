#pragma once

#include <cstddef>
#include <cstdint>

#include "dbh/plugin_api.h"

// Native provider surface for external consumers (the plugin ABI and the
// DBHook_GetApi export). Everything here is a copy of state DBHook already
// observed on the game thread; none of these functions call the engine.
namespace dbh {

void ProviderInit();
void ProviderShutdown();

// Called once per frame on the game thread, before the Lua tick. Expires async
// variable requests. It only queues work; the Lua tick performs the actual
// CppCall reads and language getter calls.
void ProviderOnFrame(std::uint64_t frame);

// True while at least one async variable request is waiting to be serviced.
bool ProviderHasPendingRequests();

// True when the Lua tick should run to refresh the language snapshot, even if
// no mod callback or variable request needs it. The boot chunk polls the
// QDR.GameManager getters and feeds them back through ProviderLanguageUpdate.
bool ProviderLanguagePollDue();
void ProviderLanguageUpdate(int gui, int audio, int subtitle);

std::uint32_t ProviderCapabilities();

int ProviderFlowSnapshot(DBH_FlowSnapshot* out);
int ProviderControllerType(std::int32_t* out);
int ProviderLanguageInfo(DBH_LanguageInfo* out);
std::uint32_t ProviderAudioRecent(DBH_AudioPost* out, std::uint32_t capacity);

std::uint32_t ProviderVarsRequest(std::uint32_t scope, std::uint32_t type,
                                  const char* name, const char* holder);
int ProviderVarsResult(std::uint32_t request_id, DBH_VarValue* out);
void ProviderVarsCancel(std::uint32_t request_id);

// Lua-tick service hooks. `ProviderNextRequest` claims one pending request;
// `ProviderCompleteRequest` stores its result. Both are called on the game
// thread by the boot chunk through the provnext/provreply bindings.
struct PendingRequest {
  std::uint32_t id;
  std::uint32_t scope;
  std::uint32_t type;
  char name[128];
  char holder[96];
};
bool ProviderNextRequest(PendingRequest* out);
void ProviderCompleteRequest(std::uint32_t id, std::uint32_t status,
                             const char* text);

}  // namespace dbh
