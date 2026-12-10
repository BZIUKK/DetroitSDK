#pragma once

// One function per unit under test. main() runs them all and reports the total.
void RunEventBusTests();
void RunConfigTests();
void RunSeqPatchTests();
void RunLuaChunkTests();
void RunScriptTraceTests();
void RunGameStateTests();
void RunProviderTests();
void RunProcessUtilTests();
void RunVersionDbTests();
void RunGuardTests();
void RunModMessageTests();
void RunUiSubstTests();
void RunUiEventsTests();
void RunSeqEventsTests();
void RunNavQueryTests();
