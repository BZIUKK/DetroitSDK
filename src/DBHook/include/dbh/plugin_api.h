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

/* Bump when the ABI changes incompatibly. The provider surface is append-only:
 * DBH_Api keeps this value and adds fields at the end. Check
 * `api->struct_size` before reading any field beyond the base table. */
#define DBH_PLUGIN_ABI_VERSION 1u

/* Version of the provider data contracts (field meanings, string encoding,
 * availability rules). This is independent of the ABI layout version. */
#define DBH_PROVIDER_SCHEMA_VERSION 1u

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
  DBH_EVENT_MOD_MESSAGE = 6,         /* DBH.Plugins.Send; data = const DBH_ModMessage* */
  DBH_EVENT_TYPE_COUNT = 7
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

/* Payload of DBH_EVENT_MOD_MESSAGE: a Lua mod called
 * `DBH.Plugins.Send(channel, text)`. Delivered synchronously on the game (Lua)
 * thread while the mod's call is on the stack, so a subscriber must copy what
 * it needs and return quickly; do slow work (speech, I/O) on its own thread.
 * Every pointer, and the struct itself, is valid only for the duration of the
 * callback. All strings are NUL-terminated. `channel` (1..63 bytes, no NUL)
 * lets several plugins share the event; ignore channels you do not own.
 * `text` carries `text_len` bytes (at most DBH_MOD_MESSAGE_MAX_TEXT) and may
 * contain embedded NULs; DBHook does not interpret or re-encode it. `sender`
 * is the sending mod's name, or "" when the call came from outside a mod. */
#define DBH_MOD_MESSAGE_MAX_CHANNEL 63u
#define DBH_MOD_MESSAGE_MAX_TEXT 65536u

typedef struct DBH_ModMessage {
  uint32_t struct_size; /* sizeof(DBH_ModMessage) as compiled into the host */
  uint32_t reserved;
  const char* sender;
  const char* channel;
  const char* text;
  uint64_t text_len;
} DBH_ModMessage;

/* `ev` is owned by the host and is valid only for the duration of this call.
 * Copy any fields you need to keep; do not store the pointer. */
typedef void (*DBH_EventFn)(const DBH_Event* ev, void* user);

/* Provider capability bits (`DBH_Api.capabilities`). A bit is set only while
 * the provider has a target-specific anchor and the data is currently
 * publishable. Consumers must still handle a provider returning unavailable. */
enum {
  DBH_CAP_FLOW = 1u << 0,
  DBH_CAP_CONTROLLER = 1u << 1,
  DBH_CAP_LANGUAGE = 1u << 2,
  DBH_CAP_AUDIO = 1u << 3,
  DBH_CAP_GAME_VARS = 1u << 4,
  DBH_CAP_UI_FILES = 1u << 5, /* ui_file_filter_add can substitute UI files */
  DBH_CAP_UI_EVENTS = 1u << 6, /* ui_event_subscribe receives movie events */
  DBH_CAP_SEQUENCE_EVENTS = 1u << 7 /* sequence_event_subscribe receives clip events */
};

/* Provider return values (functions returning int). */
enum {
  DBH_PROVIDER_INVALID = -1,
  DBH_PROVIDER_UNAVAILABLE = 0,
  DBH_PROVIDER_OK = 1
};

/* Read-only copy of the game flow state. The host fills `struct_size` only if
 * the caller left it zero; callers should set `out->struct_size =
 * sizeof(DBH_FlowSnapshot)` before calling. Strings are UTF-8, truncated to the
 * fixed arrays. The snapshot is internally consistent for one generation. */
typedef struct DBH_FlowSnapshot {
  uint32_t struct_size;
  uint32_t generation;
  uint64_t frame;
  uint32_t scene_active;
  uint32_t scan;
  uint32_t paused;
  int32_t subscene;
  char chapter[96];
  char checkpoint[96];
  char scene[96];
  char last_event[32];
} DBH_FlowSnapshot;

/* Language indices read from the game's own menu/audio/subtitle settings.
 * Values are 0..25. Confirmed on the Steam demo: 1 = English, 12 = Polish.
 * `gui` and `subtitle` are the interface and subtitle indices; this build has a
 * single text-language setting, so they normally match. `-1` means unknown.
 * The host only reports values it has read and validated on the game thread; it
 * never guesses from the OS locale (`GetSystemLanguage` is not used). Callers
 * should zero-initialize and set `struct_size = sizeof(DBH_LanguageInfo)` (zero
 * is also accepted). */
typedef struct DBH_LanguageInfo {
  uint32_t struct_size;
  uint32_t generation;
  int32_t gui;
  int32_t audio;
  int32_t subtitle;
  uint32_t reserved;
} DBH_LanguageInfo;

/* One native Wwise post observed by the audio hook. `com_id` and `name` come
 * from the host's event table; both are zero/empty when the hash is unknown.
 * The array returned by `audio_recent` is newest-first. */
typedef struct DBH_AudioPost {
  uint32_t hash;
  uint32_t com_id;
  uint64_t frame;
  uint32_t blocked;
  uint32_t reserved;
  char name[64];
} DBH_AudioPost;

/* Variable read request scope/type. */
enum {
  DBH_VAR_SCOPE_OBJECT = 0,
  DBH_VAR_SCOPE_GLOBAL = 1
};

enum {
  DBH_VAR_TYPE_FLOAT = 1,
  DBH_VAR_TYPE_INT = 2,
  DBH_VAR_TYPE_BOOL = 3,
  DBH_VAR_TYPE_STRING = 4
};

enum {
  DBH_VAR_STATUS_OK = 0,
  DBH_VAR_STATUS_PENDING = 1,
  DBH_VAR_STATUS_UNAVAILABLE = 2,
  DBH_VAR_STATUS_ERROR = 3
};

/* Result of a variable read. For FLOAT, `float_value` is set; for INT/BOOL,
 * `int_value`; for STRING, `string_value` is UTF-8/truncated. Callers should
 * zero-initialize and set `struct_size = sizeof(DBH_VarValue)` (zero is also
 * accepted). */
typedef struct DBH_VarValue {
  uint32_t struct_size;
  uint32_t type;
  uint32_t status;
  uint32_t reserved;
  int64_t int_value;
  double float_value;
  char string_value[128];
} DBH_VarValue;

/* One file of a UI_MENU_RESOURCE container, offered to UI file filters as the
 * engine loads it: the Scaleform movie (for example "MENU_OPTIONS_PC.gfx"),
 * then its images, already inflated. `data` is the engine's own buffer:
 * read-only, valid only during the filter call. Identify a file by `name` and
 * check its bytes (e.g. a hash) before patching: the same name can carry
 * different bytes in another game build or language. */
typedef struct DBH_UiFile {
  uint32_t struct_size; /* sizeof(DBH_UiFile) as compiled into the host */
  uint32_t size;        /* bytes at `data` */
  const char* name;     /* NUL-terminated file name inside the container */
  const uint8_t* data;
} DBH_UiFile;

/* Filled by a filter that replaces a file. `data` and `size` describe the
 * complete replacement; the host copies it into an engine allocation before
 * the filter's caller returns, so `data` only has to stay valid until the
 * filter is called again or removed. A replacement must be self-consistent
 * (for a movie, its header length must match `size`). */
typedef struct DBH_UiFileReplacement {
  const void* data;
  uint32_t size; /* 1 .. DBH_UI_FILE_MAX_SIZE */
  uint32_t reserved;
} DBH_UiFileReplacement;

#define DBH_UI_FILE_MAX_SIZE (256u * 1024u * 1024u)

/* Return 1 after filling `out` to replace the file, 0 to leave it. Filters run
 * in registration order; the first replacement wins and later filters are not
 * called for that file. Called on whichever thread the engine reads the
 * resource on, which may not be the game/Lua thread, under the crash guard:
 * decide and return quickly, be thread-safe, and do not call into the engine. */
typedef int (*DBH_UiFileFilterFn)(const DBH_UiFile* file, DBH_UiFileReplacement* out,
                                  void* user);

/* One event a Scaleform movie sent to the engine: ActionScript
 * `QDF_SendEvent(name, data)` on a QD_UI_DATA movie, observed as the engine
 * receives it, whatever owns the movie (a Lua UI controller or a native
 * service). The engine handles the event exactly as it would without DBHook;
 * a subscriber only observes it. `name` is the event name, UTF-8,
 * NUL-terminated. The struct and `name` are valid only during the callback.
 * Read members of the event's data object with ui_event_get_string and
 * ui_event_get_number, passing this struct, during the callback only. */
typedef struct DBH_UiEvent {
  uint32_t struct_size; /* sizeof(DBH_UiEvent) as compiled into the host */
  uint32_t reserved;
  const char* name;
  uint64_t sequence; /* 1, 2, ... per delivered event, process-wide */
} DBH_UiEvent;

#define DBH_UI_EVENT_MAX_PREFIX 63u

/* Called on the thread that advances the movie (which may not be the game/Lua
 * thread) while the movie's ActionScript is on the stack, under the crash
 * guard: copy what you need and return quickly; do slow work (speech, I/O) on
 * your own thread. */
typedef void (*DBH_UiEventFn)(const DBH_UiEvent* ev, void* user);

/* A clip ("movie") of a cinematic sequence started or stopped. Every
 * cutscene, scripted scene and ambient loop is a named sequence whose named
 * clips start and stop. Names are the engine's own strings, as stored in the
 * sequence resources. Observed as the engine reports the clip; the engine plays it
 * exactly as it would without DBHook. `names_known` is 0 when the clip's
 * resource was not resident and its names could not be read without calling
 * the engine; the event is still delivered, with empty names. */
enum {
  DBH_SEQUENCE_CLIP_START = 1,
  DBH_SEQUENCE_CLIP_STOP = 2
};

#define DBH_SEQUENCE_NAME_MAX 160u
#define DBH_SEQUENCE_CLIP_NAME_MAX 64u

typedef struct DBH_SequenceEvent {
  uint32_t struct_size; /* sizeof(DBH_SequenceEvent) as compiled into the host */
  uint32_t kind;        /* DBH_SEQUENCE_CLIP_START or DBH_SEQUENCE_CLIP_STOP */
  uint64_t movie;       /* the playing clip object; pairs a start with its stop.
                           Objects are pooled: a later clip can reuse one. */
  uint64_t sequence_number; /* 1, 2, ... per delivered event, process-wide */
  uint32_t names_known; /* 1 when `sequence` and `clip` were read */
  uint32_t reserved;
  char sequence[DBH_SEQUENCE_NAME_MAX];   /* UTF-8, NUL-terminated, truncated */
  char clip[DBH_SEQUENCE_CLIP_NAME_MAX];  /* UTF-8, NUL-terminated, truncated */
} DBH_SequenceEvent;

/* Called on the thread that runs the sequences (which may not be the game/Lua
 * thread) while the engine starts or stops the clip, under the crash guard:
 * copy what you need and return quickly; do slow work on your own thread. */
typedef void (*DBH_SequenceEventFn)(const DBH_SequenceEvent* ev, void* user);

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

  /* --- Provider surface (append-only, schema 1) -------------------------
   * All provider calls are safe from any thread. They never call the engine;
   * they copy state the host has already observed at a game-thread safe point.
   * A provider returns DBH_PROVIDER_UNAVAILABLE until its capability is live.
   * Strings are fixed arrays and copied into the caller's struct; no pointer
   * remains valid after the call.
   */
  uint32_t provider_schema_version; /* == DBH_PROVIDER_SCHEMA_VERSION */
  uint32_t (*capabilities)(void);   /* DBH_CAP_* bitmask */

  /* Flow state (scene/chapter/checkpoint/pause). */
  int (*flow_snapshot)(DBH_FlowSnapshot* out);

  /* Current controller type: 0 PS4, 1 Xbox, 2 keyboard, 3 mouse. */
  int (*controller_type)(int32_t* out);

  /* Menu/audio/subtitle language indices, polled from the game's own getters. */
  int (*language_info)(DBH_LanguageInfo* out);

  /* Copy up to `capacity` recent audio posts, newest first. Returns the number
   * copied (0 is valid when the ring is empty or audio is unavailable). */
  uint32_t (*audio_recent)(DBH_AudioPost* out, uint32_t capacity);

  /* Queue a variable read. Returns a non-zero request id, or 0 if the queue is
   * full/unavailable. `name` is a global name or an object GUID; `holder` is
   * the holder GO name for object scope and may be null for global scope.
   * The caller owns the strings only for the duration of this call. */
  uint32_t (*vars_request)(uint32_t scope, uint32_t type, const char* name,
                           const char* holder);

  /* Copy the result for `request_id`. Returns DBH_PROVIDER_OK when a result was
   * copied (inspect `out->status` for its outcome), UNAVAILABLE while pending,
   * or INVALID for an unknown/cancelled id. The result remains readable until
   * the request is cancelled or its slot is recycled. */
  int (*vars_result)(uint32_t request_id, DBH_VarValue* out);

  /* Release a request and its result slot. Safe to call more than once. */
  void (*vars_cancel)(uint32_t request_id);

  /* --- UI file substitution (append-only; check struct_size) -------------
   * Register/unregister a filter for UI_MENU_RESOURCE files as the engine
   * loads them; nothing on disk is read or written. Each returns 1 on
   * success; add fails for a null fn, a duplicate (fn, user) pair or a full
   * table. Registration works before the capability is live, but a filter
   * only runs while DBH_CAP_UI_FILES is set. Register before the target menu
   * loads (normally from DBH_PluginInit): a file already loaded is not
   * offered again until the engine reloads it. */
  int (*ui_file_filter_add)(DBH_UiFileFilterFn fn, void* user);
  int (*ui_file_filter_remove)(DBH_UiFileFilterFn fn, void* user);

  /* --- UI movie events (append-only; check struct_size) ------------------
   * Subscribe `fn` to the events whose name starts with `name_prefix`
   * (1..DBH_UI_EVENT_MAX_PREFIX bytes, case-sensitive); the host copies the
   * prefix. Returns 1 on success; fails for a null fn, an empty or too long
   * prefix, a duplicate (prefix, fn, user) triple or a full table. Works
   * before the capability is live; callbacks run only while
   * DBH_CAP_UI_EVENTS is set. Events whose name no subscriber's prefix
   * matches are not read beyond their name. */
  int (*ui_event_subscribe)(const char* name_prefix, DBH_UiEventFn fn, void* user);
  int (*ui_event_unsubscribe)(const char* name_prefix, DBH_UiEventFn fn, void* user);

  /* Read member `member` of the data object of `ev`, which must be the event
   * currently being delivered to the caller on this thread. A string member
   * is copied, UTF-8, NUL-terminated and truncated to `capacity` bytes, with
   * the full length in `*out_len` when it is not null. A number member is
   * read as a double (int, uint, number and boolean members convert).
   * Returns DBH_PROVIDER_OK, DBH_PROVIDER_UNAVAILABLE when the member is
   * absent or of another type, or DBH_PROVIDER_INVALID for a bad argument or
   * an `ev` that is not being delivered. The read uses Scaleform's own
   * GetMember on the event's object, as the engine's handlers do; nothing is
   * written to the movie. */
  int (*ui_event_get_string)(const DBH_UiEvent* ev, const char* member, char* buf,
                             uint32_t capacity, uint32_t* out_len);
  int (*ui_event_get_number)(const DBH_UiEvent* ev, const char* member, double* out);

  /* --- Sequence clip events (append-only; check struct_size) -------------
   * Subscribe `fn` to every clip start and stop. Returns 1 on success; fails
   * for a null fn, a duplicate (fn, user) pair or a full table. Works before
   * the capability is live; callbacks run only while DBH_CAP_SEQUENCE_EVENTS
   * is set. */
  int (*sequence_event_subscribe)(DBH_SequenceEventFn fn, void* user);
  int (*sequence_event_unsubscribe)(DBH_SequenceEventFn fn, void* user);
} DBH_Api;

/* In-process consumer entry point (not part of the plugin load path). Pass
 * DBH_PLUGIN_ABI_VERSION and the size of the DBH_Api your build knows about;
 * the host returns null when the ABI is incompatible. Check the returned
 * table's `struct_size` before reading fields beyond your own definition. The
 * pointer refers to static host storage and stays valid for the process. */
const DBH_Api* DBHook_GetApi(uint32_t abi_version, uint32_t caller_struct_size);

/* Size of the provider-extended table. A consumer built against this header
 * should require `api->struct_size >= sizeof(DBH_Api)` before using any field
 * above; a consumer that only needs the base fields can keep the older check. */
#define DBH_API_CURRENT_SIZE ((uint32_t)sizeof(DBH_Api))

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
