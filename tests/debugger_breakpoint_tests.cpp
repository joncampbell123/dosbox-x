#if C_DEBUG && C_HEAVY_DEBUG

#include <gtest/gtest.h>

// Declared in include/debug.h and src/debug/debug_mcp.h; repeated here because this file is
// compiled inside debug.cpp, which already includes both. AddBPINT3 activates every row, as
// entering the debugger does.
bool DEBUG_Breakpoint(void);
bool DEBUG_ExecuteCommand(const char* command);
void AddBPINT3(void);

// The debugger's own commands and the per-instruction check the CPU calls: they are the only
// way into a breakpoint row, and nothing else in the suite reaches them.
TEST(DebuggerMemoryBreakpoint, TheArmedByteIsTheOneItCompares)
{
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 042")) << "the byte could not be written";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPM 9000:0000")) << "the row could not be armed";
	AddBPINT3();

	EXPECT_FALSE(DEBUG_Breakpoint()) << "a row armed on 42 stopped with the byte still 42";

	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 043"));
	EXPECT_TRUE(DEBUG_Breakpoint()) << "a row armed on 42 did not stop when the byte became 43";

	EXPECT_TRUE(DEBUG_ExecuteCommand("BPDEL *")) << "the row could not be removed";
}

#endif
