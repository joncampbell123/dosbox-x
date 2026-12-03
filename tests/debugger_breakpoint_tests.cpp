#if C_DEBUG && C_HEAVY_DEBUG

#include <gtest/gtest.h>

// Precedes debug.h, which declares the first two; AddBPINT3 has no header and
// activates every row, as entering the debugger does.
bool DEBUG_Breakpoint(void);
bool DEBUG_ExecuteCommand(const char* command);
void AddBPINT3(void);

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

// A protected-mode row cannot be read in real mode; the row behind it still has to be checked.
TEST(DebuggerMemoryBreakpoint, TheRowBehindOneThatCannotBeReadStillFires)
{
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 042")) << "the byte could not be written";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPM 9000:0000")) << "the row could not be armed";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPPM 0010:0000")) << "the protected-mode row could not be armed";
	AddBPINT3();

	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 043"));
	EXPECT_TRUE(DEBUG_Breakpoint()) << "a memory row behind a protected-mode row did not fire";

	EXPECT_TRUE(DEBUG_ExecuteCommand("BPDEL *")) << "the rows could not be removed";
}

#endif
