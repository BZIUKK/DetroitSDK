/* DBHook native plugin ABI.
 *
 * A plugin is a DLL placed in a `plugins\` folder next to DBHook.dll. It
 * exports `DBH_PluginInit`, which DBHook calls with a pointer to the host API
 * after the hook framework is online. The plugin registers event callbacks and
 * is otherwise passive; it never has to know any engine address.
 *
 * The contract is deliberately C and pointer/size-stable: a plugin built with a
 * different compiler or language can target it. `DBH_Api.struct_size` lets the
 * host and plugin agree on the fields that exist; always check `abi_version`
 * before using the table.
 */
#ifndef DBH_PLUGIN_API_H
#define DBH_PLUGIN_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bump when the ABI changes incompatibly. */
#define DBH_PLUGIN_ABI_VERSION 1u

/* Export names. */
#define DBH_PLUGIN_INIT_NAME "DBH_PluginInit"
#define DBH_PLUGIN_SHUTDOWN_NAME "DBH_PluginShutdown"

/* Event kinds (mirror dbh::EventType in event_bus.h). */
enum {
  DBH_EVENT_NONE = 0,
  DBH_EVENT_FRAME_BEGIN = 1,         /* once per dispatcher pass; data = scheduler */
  DBH_EVENT_FRAME_END = 2,           /* once per dispatcher pass; data = scheduler */
  DBH_EVENT_FRAME_TASK = 3,          /* once per FP task slot; task = slot index */
  DBH_EVENT_SCRIPT_EVENT = 4,        /* once per Luna SendEvent; data = lua_State* */
  DBH_EVENT_SCRIPT_SYSTEM_READY = 5, /* GCP_SCRIPT_EVENT registrar ran */
  DBH_EVENT_TYPE_COUNT = 6
};

/* Logging severities (DBH_Api.log). */
enum {
  DBH_LOG_INFO = 0,
  DBH_LOG_WARN = 1,
  DBH_LOG_ERROR = 2
};

/* The event delivered to a subscriber. Layout-identical to dbh::Event. */
typedef struct DBH_Event {
  uint32_t type;  /* one of the DBH_EVENT_* values */
  uint32_t task;  /* FP task/slot index; valid for DBH_EVENT_FRAME_TASK */
  uint64_t frame; /* engine frame counter (0 when unknown) */
  void* data;     /* event-specific pointer (scheduler, lua_State*, ...) */
} DBH_Event;

/* `ev` is owned by the host and is valid only for the duration of this call.
 * Copy any fields you need to keep; do not store the pointer. */
typedef void (*DBH_EventFn)(const DBH_Event* ev, void* user);

/* Host services handed to the plugin. Calling any of these from an event
 * callback is allowed (publish/subscribe are reentrant). */
typedef struct DBH_Api {
  uint32_t abi_version; /* == DBH_PLUGIN_ABI_VERSION */
  uint32_t struct_size; /* sizeof(DBH_Api) as compiled into the host */

  /* Subscribe/unsubscribe `fn` for `type`; returns 1 on success. */
  int (*subscribe)(uint32_t type, DBH_EventFn fn, void* user);
  int (*unsubscribe)(uint32_t type, DBH_EventFn fn, void* user);

  /* Diagnostics: events published so far. */
  uint64_t (*published_count)(uint32_t type);
  uint64_t (*total_published)(void);

  /* Write `msg` to the host log at `level` (DBH_LOG_*). */
  void (*log)(int level, const char* msg);

  /* Host build identity. */
  const char* (*sdk_version)(void);
  const char* (*target_label)(void);
} DBH_Api;

/* Plugin entry point. Return non-zero on success. `api` is valid for the
 * lifetime of the process.
 *
 * If the plugin returns 0 it must not leave anything installed: the host does
 * not unload a rejected plugin (it may already have subscribed before deciding
 * to fail), so a subscription without a matching shutdown call would outlive it. */
typedef int (*DBH_PluginInitFn)(const DBH_Api* api);

/* Optional: called during host shutdown, in reverse load order. */
typedef void (*DBH_PluginShutdownFn)(void);

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif /* DBH_PLUGIN_API_H */
