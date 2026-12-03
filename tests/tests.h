#pragma once

// One function per unit under test. main() runs them all and reports the total.
void RunEventBusTests();
void RunConfigTests();
void RunSeqPatchTests();
void RunLuaChunkTests();
void RunScriptTraceTests();
void RunGameStateTests();
void RunProcessUtilTests();
void RunVersionDbTests();
void RunGuardTests();
