#include "dbhsdk/version.h"

// DBHSDK grows into the recovered engine interface layer (singletons, COM_*
// reflection helpers, hook primitives). Phase 0 intentionally ships an almost
// empty translation unit so the library links and the build is provably green.
namespace dbhsdk {

const char* version_string() { return DBHSDK_VERSION_STRING; }

}  // namespace dbhsdk
