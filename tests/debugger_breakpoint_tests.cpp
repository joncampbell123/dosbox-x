#if C_DEBUG && C_HEAVY_DEBUG

#include <gtest/gtest.h>

// Precedes debug.h, which declares the first two; AddBPINT3 has no header and
// activates every row, as entering the debugger does.
bool DEBUG_Breakpoint(void);
bool DEBUG_ExecuteCommand(const char* command);
void AddBPINT3(void);
// The MCP module's message capture, exported for the suite.
void DEBUG_MCP_BeginCapture(void);
std::string DEBUG_MCP_EndCapture(void);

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

TEST(DebuggerMemoryBreakpoint, ALinearRowKeepsTheByteAtItsOffset)
{
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 1000:0000 042")) << "the byte could not be written";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPLM 10000")) << "the row could not be armed";
	AddBPINT3();

	EXPECT_FALSE(DEBUG_Breakpoint()) << "a linear row armed on 42 stopped with the byte still 42";

	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 1000:0000 043"));
	EXPECT_TRUE(DEBUG_Breakpoint()) << "a linear row armed on 42 did not stop when the byte became 43";

	EXPECT_TRUE(DEBUG_ExecuteCommand("BPDEL *")) << "the row could not be removed";
}

TEST(DebuggerMemoryBreakpoint, ARowBehindAnUnreadableAddressStillFires)
{
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 042")) << "the byte could not be written";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPM 9000:0000")) << "the row could not be armed";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPLM FFFFFFF0")) << "the unreadable row could not be armed";
	AddBPINT3();

	EXPECT_FALSE(DEBUG_Breakpoint()) << "the unreadable row stopped the check by itself";

	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 043"));
	EXPECT_TRUE(DEBUG_Breakpoint()) << "a memory row behind an unreadable one did not fire";

	EXPECT_TRUE(DEBUG_ExecuteCommand("BPDEL *")) << "the rows could not be removed";
}

#if (defined(C_SDL2_NET) && C_SDL2_NET) || (defined(C_SDL_NET) && C_SDL_NET)

TEST(DebuggerMemoryBreakpoint, TheListShowsTheArmedByteAndNoValueAsQuestionMarks)
{
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 042")) << "the byte could not be written";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPM 9000:0000")) << "the row could not be armed";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPPM 0010:0000")) << "the protected-mode row could not be armed";

	DEBUG_MCP_BeginCapture();
	EXPECT_TRUE(DEBUG_ExecuteCommand("BPLIST"));
	std::string list = DEBUG_MCP_EndCapture();

	EXPECT_NE(list.find("00. BPPM 0010:00000000 (?\?)"), std::string::npos) << list;
	EXPECT_NE(list.find("01. BPMEM 9000:0000 (42)"), std::string::npos) << list;

	EXPECT_TRUE(DEBUG_ExecuteCommand("BPDEL *")) << "the rows could not be removed";
}

TEST(DebuggerMemoryBreakpoint, TheListShowsTheByteAfterAFire)
{
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 042")) << "the byte could not be written";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPM 9000:0000")) << "the row could not be armed";
	AddBPINT3();

	ASSERT_FALSE(DEBUG_Breakpoint()) << "the row stopped with the byte still 42";
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 9000:0000 043"));
	ASSERT_TRUE(DEBUG_Breakpoint()) << "the row did not stop when the byte became 43";

	DEBUG_MCP_BeginCapture();
	EXPECT_TRUE(DEBUG_ExecuteCommand("BPLIST"));
	std::string list = DEBUG_MCP_EndCapture();
	EXPECT_NE(list.find("01. BPMEM 9000:0000 (43)"), std::string::npos) << list;

	EXPECT_TRUE(DEBUG_ExecuteCommand("BPDEL *")) << "the row could not be removed";
}

TEST(DebuggerMemoryBreakpoint, ALinearRowListsTheByteAtItsOffset)
{
	ASSERT_TRUE(DEBUG_ExecuteCommand("SM 1000:0000 042")) << "the byte could not be written";
	ASSERT_TRUE(DEBUG_ExecuteCommand("BPLM 10000")) << "the row could not be armed";

	DEBUG_MCP_BeginCapture();
	EXPECT_TRUE(DEBUG_ExecuteCommand("BPLIST"));
	std::string list = DEBUG_MCP_EndCapture();
	EXPECT_NE(list.find("00. BPLM 00010000 (42)"), std::string::npos) << list;

	EXPECT_TRUE(DEBUG_ExecuteCommand("BPDEL *")) << "the row could not be removed";
}

#endif

#endif
