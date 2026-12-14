#if defined(C_DEBUG) && defined(C_DOSBOX_AGENT)
#include "agent/agent_bridge.h"
#include "agent/agent_protocol.h"
#include "agent/agent_server.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#ifdef WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace {

dosbox_agent::AgentConfig MakeTestConfig()
{
    // session.start resolves the mount path with realpath() on POSIX, which fails
    // unless the directory exists. Windows only normalizes the path text.
#ifdef WIN32
    _mkdir("tests/agent/runtime");
#else
    mkdir("tests/agent/runtime", 0755);
#endif

    dosbox_agent::AgentConfig config;
    config.transport = dosbox_agent::AgentTransport::NamedPipe;
    config.endpoint = R"(\\.\pipe\dosbox-agent-unit-test)";
    config.dosbox_workdir = "tests/agent/runtime";
    config.request_timeout_ms = 5000;
    config.max_message_bytes = 1024;
    config.max_memory_read_bytes = 64;
    config.max_trace_events = 16;
    return config;
}

std::string StartFixtureSession(dosbox_agent::AgentServer* server)
{
    const std::string response = server->HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"start\",\"method\":\"session.start\","
            "\"params\":{\"target\":{\"command\":\"AGENTFIX.COM\",\"arguments\":[]},"
            "\"mounts\":[{\"drive\":\"C\",\"host_path\":\"tests/agent/runtime\"}],\"break_at\":\"entry\"}}");
    EXPECT_NE(std::string::npos, response.find("\"session_id\":\"ses-1\""));
    EXPECT_NE(std::string::npos, response.find("\"state\":\"stopped\""));
    EXPECT_NE(std::string::npos, response.find("\"kind\":\"startup\""));
    return response;
}

TEST(AgentConfig, LoadsOnlyTheExplicitConfigFile)
{
    dosbox_agent::AgentConfig config;
    std::string error;

    ASSERT_TRUE(dosbox_agent::AGENT_LoadConfigFile("tests/agent/agent-test.env", &config, &error)) << error;
    EXPECT_EQ(dosbox_agent::AgentTransport::NamedPipe, config.transport);
    EXPECT_EQ("\\\\.\\pipe\\dosbox-agent-test", config.endpoint);
    EXPECT_EQ(5000U, config.request_timeout_ms);
    EXPECT_EQ(static_cast<std::size_t>(1048576), config.max_message_bytes);
    EXPECT_EQ(static_cast<std::size_t>(65536), config.max_memory_read_bytes);
    EXPECT_EQ(static_cast<std::size_t>(10000), config.max_trace_events);
    EXPECT_TRUE(config.test_profile);
    EXPECT_NE(std::string::npos, config.dosbox_workdir.find("tests"));
    EXPECT_NE(std::string::npos, config.dosbox_workdir.find("runtime"));

    EXPECT_FALSE(dosbox_agent::AGENT_LoadConfigFile("tests/agent/missing.env", &config, &error));
    EXPECT_FALSE(error.empty());
}

TEST(AgentConfig, StartupLogContainsResolvedLimits)
{
    dosbox_agent::AgentConfig config;
    std::string error;
    ASSERT_TRUE(dosbox_agent::AGENT_LoadConfigFile("tests/agent/agent-test.env", &config, &error)) << error;

    const std::string log = dosbox_agent::AGENT_FormatStartupLog(config);
    EXPECT_NE(std::string::npos, log.find("\"endpoint\":\"\\\\\\\\.\\\\pipe\\\\dosbox-agent-test\""));
    EXPECT_NE(std::string::npos, log.find("\"request_timeout_ms\":5000"));
    EXPECT_NE(std::string::npos, log.find("\"max_memory_read_bytes\":65536"));
}

TEST(AgentBridge, RejectsPumpFromNonEmulationThread)
{
    dosbox_agent::EmulationThreadQueue queue;
    ASSERT_TRUE(queue.BindToCurrentThread());

    std::atomic<int> calls(0);
    ASSERT_NE(0U, queue.Submit([&calls](const std::uint64_t) { ++calls; }));

    std::size_t foreign_pump_count = 1;
    std::thread foreign_thread([&queue, &foreign_pump_count]() {
        foreign_pump_count = queue.Pump();
    });
    foreign_thread.join();

    EXPECT_EQ(0U, foreign_pump_count);
    EXPECT_EQ(0, calls.load());
    EXPECT_EQ(1U, queue.Pump());
    EXPECT_EQ(1, calls.load());
}

TEST(AgentBridge, PreservesSubmissionOrderUnderConcurrentLoad)
{
    const int command_count = 1000;
    dosbox_agent::EmulationThreadQueue queue;
    ASSERT_TRUE(queue.BindToCurrentThread());

    std::vector<std::uint64_t> completed;
    completed.reserve(command_count);
    std::atomic<int> submitted(0);
    std::atomic<int> rejected(0);
    std::vector<std::thread> workers;
    for (int worker = 0; worker < 8; ++worker) {
        workers.emplace_back([&queue, &completed, &submitted, &rejected, command_count]() {
            for (;;) {
                const int index = submitted.fetch_add(1);
                if (index >= command_count)
                    return;
                if (queue.Submit([&completed](const std::uint64_t sequence) {
                        completed.push_back(sequence);
                    }) == 0) {
                    ++rejected;
                }
            }
        });
    }
    for (std::vector<std::thread>::iterator it = workers.begin(); it != workers.end(); ++it)
        it->join();

    EXPECT_EQ(0, rejected.load());
    EXPECT_EQ(static_cast<std::size_t>(command_count), queue.Pump());
    ASSERT_EQ(static_cast<std::size_t>(command_count), completed.size());
    for (std::size_t index = 0; index < completed.size(); ++index)
        EXPECT_EQ(static_cast<std::uint64_t>(index + 1), completed[index]);
}

TEST(AgentBridge, DelaysRetriesAndDropsPendingCommandsOnShutdown)
{
    dosbox_agent::EmulationThreadQueue queue;
    ASSERT_TRUE(queue.BindToCurrentThread());

    std::atomic<int> calls(0);
    ASSERT_NE(0U, queue.SubmitAfter(20, [&calls](const std::uint64_t) { ++calls; }));
    EXPECT_EQ(0U, queue.Pump());
    EXPECT_EQ(0, calls.load());

    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    EXPECT_EQ(1U, queue.Pump());
    EXPECT_EQ(1, calls.load());

    ASSERT_NE(0U, queue.SubmitAfter(20, [&calls](const std::uint64_t) { ++calls; }));
    queue.Shutdown();
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    EXPECT_EQ(0U, queue.Pump());
    EXPECT_EQ(1, calls.load());
}

TEST(AgentProtocol, RejectsInvalidRequestsAndOversizedMessages)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;

    EXPECT_NE(std::string::npos, server.HandleJsonRpc("{\"method\":\"agent.capabilities\"}").find("\"code\":-32600"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":\"unknown\",\"method\":\"unknown.method\"}").find("\"code\":-32601"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":\"bad\",\"method\":\"agent.capabilities\",\"params\":[]}").find("\"code\":-32600"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(std::string(1025, 'x')).find("REQUEST_TOO_LARGE"));
}

TEST(AgentProtocol, ReportsBuildCapabilitiesAndLimits)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;

    const std::string response = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"capabilities\",\"method\":\"agent.capabilities\"}");
    EXPECT_NE(std::string::npos, response.find("\"debugger\":true"));
#ifdef C_HEAVY_DEBUG
    EXPECT_NE(std::string::npos, response.find("\"cpu\":true"));
#else
    EXPECT_NE(std::string::npos, response.find("\"cpu\":false"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"trace\",\"method\":\"trace.start\",\"params\":{}}").find("CAPABILITY_UNAVAILABLE"));
#endif
    EXPECT_NE(std::string::npos, response.find("\"segmented\""));
    EXPECT_NE(std::string::npos, response.find("\"linear\""));
    EXPECT_NE(std::string::npos, response.find("\"physical\""));
    EXPECT_NE(std::string::npos, response.find("\"max_memory_read_bytes\":64"));
    EXPECT_NE(std::string::npos, response.find("\"input\":{\"keyboard\":true,\"mouse\":true}"));
    EXPECT_NE(std::string::npos, response.find("\"machine_state\":{\"load\":true,\"save\":true}")) << response;
}

TEST(AgentLifecycle, StopsAndRestartsTheSameServer)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    EXPECT_TRUE(server.IsStarted());

    server.Stop();
    EXPECT_FALSE(server.IsStarted());

    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    EXPECT_TRUE(server.IsStarted());
    server.Stop();
    EXPECT_FALSE(server.IsStarted());
}

TEST(AgentSession, EnforcesSingleSessionAndStartupStopState)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string status = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"status\",\"method\":\"session.status\",\"params\":{\"session_id\":\"ses-1\"}}");
    EXPECT_NE(std::string::npos, status.find("\"state\":\"stopped\""));
    EXPECT_NE(std::string::npos, status.find("\"state_revision\":1"));

    const std::string second_start = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"second\",\"method\":\"session.start\","
            "\"params\":{\"target\":{\"command\":\"SECOND.COM\"},\"mounts\":[{\"drive\":\"C\",\"host_path\":\"tests/agent/runtime\"}],\"break_at\":\"entry\"}}");
    EXPECT_NE(std::string::npos, second_start.find("SESSION_BUSY"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"status-after\",\"method\":\"session.status\",\"params\":{\"session_id\":\"ses-1\"}}").find("\"state_revision\":1"));
}

TEST(AgentSession, ReusesCompletedStartRequestAndRejectsConflicts)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;

    const std::string request =
            "{\"jsonrpc\":\"2.0\",\"id\":\"start\",\"method\":\"session.start\","
            "\"params\":{\"target\":{\"command\":\"AGENTFIX.COM\",\"arguments\":[]},"
            "\"mounts\":[{\"drive\":\"C\",\"host_path\":\"tests/agent/runtime\"}],\"break_at\":\"entry\"}}";
    const std::string first = server.HandleJsonRpc(request);
    const std::string retry = server.HandleJsonRpc(request);
    EXPECT_EQ(first, retry);
    EXPECT_NE(std::string::npos, retry.find("\"session_id\":\"ses-1\""));

    const std::string conflict = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"start\",\"method\":\"session.start\","
            "\"params\":{\"target\":{\"command\":\"OTHER.COM\",\"arguments\":[]},"
            "\"mounts\":[{\"drive\":\"C\",\"host_path\":\"tests/agent/runtime\"}],\"break_at\":\"entry\"}}");
    EXPECT_NE(std::string::npos, conflict.find("REQUEST_ID_CONFLICT"));
}

TEST(AgentSession, BlocksStateOperationsWhileRunningAndWaitsForPause)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string continued = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"continue\",\"method\":\"execution.continue\",\"params\":{\"session_id\":\"ses-1\"}}");
    EXPECT_NE(std::string::npos, continued.find("\"operation_id\":\"op-1\""));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"registers\",\"method\":\"state.get_registers\",\"params\":{\"session_id\":\"ses-1\"}}").find("TARGET_RUNNING"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"read\",\"method\":\"memory.read\",\"params\":{\"session_id\":\"ses-1\"}}").find("TARGET_RUNNING"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"write\",\"method\":\"memory.write\",\"params\":{\"session_id\":\"ses-1\"}}").find("TARGET_RUNNING"));

    const std::string timed_out = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"wait\",\"method\":\"execution.wait\",\"params\":{\"session_id\":\"ses-1\",\"operation_id\":\"op-1\",\"timeout_ms\":1}}");
    EXPECT_NE(std::string::npos, timed_out.find("\"running\":true"));
    EXPECT_EQ(std::string::npos, timed_out.find("stop_reason"));

    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"pause\",\"method\":\"execution.pause\",\"params\":{\"session_id\":\"ses-1\"}}").find("\"operation_id\":\"op-2\""));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"wait-pause\",\"method\":\"execution.wait\",\"params\":{\"session_id\":\"ses-1\",\"operation_id\":\"op-2\",\"timeout_ms\":1}}").find("\"kind\":\"pause\""));
}

TEST(AgentSession, ReportsProgramThatExitsByItself)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string continued = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"continue\",\"method\":\"execution.continue\",\"params\":{\"session_id\":\"ses-1\"}}");
    EXPECT_NE(std::string::npos, continued.find("\"operation_id\":\"op-1\""));

    // The real adapter reports this when DEBUGBOX returns.
    dosbox_agent::AGENT_NotifyTargetExited();

    const std::string finished = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"wait\",\"method\":\"execution.wait\",\"params\":{\"session_id\":\"ses-1\",\"operation_id\":\"op-1\",\"timeout_ms\":1}}");
    EXPECT_EQ(std::string::npos, finished.find("\"running\":true"));
    EXPECT_NE(std::string::npos, finished.find("\"state\":\"exited\""));
    EXPECT_NE(std::string::npos, finished.find("\"kind\":\"program_exit\""));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"status\",\"method\":\"session.status\",\"params\":{\"session_id\":\"ses-1\"}}").find("\"state\":\"exited\""));
}

TEST(AgentSession, ReusesCompletedRequestResultsAndRejectsConflicts)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string request =
            "{\"jsonrpc\":\"2.0\",\"id\":\"operation\",\"method\":\"execution.continue\",\"params\":{\"session_id\":\"ses-1\"}}";
    const std::string first = server.HandleJsonRpc(request);
    const std::string retry = server.HandleJsonRpc(request);
    EXPECT_EQ(first, retry);
    EXPECT_NE(std::string::npos, retry.find("\"operation_id\":\"op-1\""));

    const std::string conflict = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"operation\",\"method\":\"execution.pause\",\"params\":{\"session_id\":\"ses-1\"}}");
    EXPECT_NE(std::string::npos, conflict.find("REQUEST_ID_CONFLICT"));
}

TEST(AgentInput, QueuesKeyboardEventsAndRejectsBadOnes)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;

    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"early\",\"method\":\"input.keyboard\","
            "\"params\":{\"session_id\":\"ses-1\",\"events\":[{\"key\":\"a\"}]}}").find("SESSION_NOT_FOUND"));

    StartFixtureSession(&server);

    // A tap is a press plus a release 50 ms later by default, so three events end at 50 + 10 ms.
    const std::string queued = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"keys\",\"method\":\"input.keyboard\",\"params\":{\"session_id\":\"ses-1\","
            "\"events\":[{\"key\":\"a\"},{\"key\":\"enter\",\"action\":\"press\",\"delay_ms\":10}]}}");
    EXPECT_NE(std::string::npos, queued.find("\"queued\":3")) << queued;
    EXPECT_NE(std::string::npos, queued.find("\"scheduled_ms\":60")) << queued;

    const std::string held = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"hold\",\"method\":\"input.keyboard\",\"params\":{\"session_id\":\"ses-1\","
            "\"events\":[{\"key\":\"lshift\",\"action\":\"tap\",\"delay_ms\":5,\"hold_ms\":200}]}}");
    EXPECT_NE(std::string::npos, held.find("\"scheduled_ms\":205")) << held;

    const char* const invalid[] = {
        "{\"session_id\":\"ses-1\"}",
        "{\"session_id\":\"ses-1\",\"events\":[]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"key\":\"nokey\"}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"key\":\"a\",\"action\":\"hold\"}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"key\":\"a\",\"delay_ms\":-1}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"key\":\"a\",\"delay_ms\":60001}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"key\":\"a\",\"action\":\"press\",\"hold_ms\":5}]}",
        "{\"session_id\":\"ses-1\",\"events\":[\"a\"]}",
    };
    for (std::size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        const char* const params = invalid[index];
        const std::string response = server.HandleJsonRpc(
                "{\"jsonrpc\":\"2.0\",\"id\":\"bad-" + std::to_string(index) +
                "\",\"method\":\"input.keyboard\",\"params\":" + params + "}");
        EXPECT_NE(std::string::npos, response.find("-32602")) << params << " -> " << response;
    }
}

TEST(AgentInput, QueuesMouseEventsAndRejectsBadOnes)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    // A click is a press plus a release 50 ms later by default: move, then 20 + 50 ms.
    const std::string queued = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"mouse\",\"method\":\"input.mouse\",\"params\":{\"session_id\":\"ses-1\","
            "\"events\":[{\"action\":\"move\",\"dx\":-40,\"dy\":16},{\"action\":\"click\",\"button\":\"right\",\"delay_ms\":20}]}}");
    EXPECT_NE(std::string::npos, queued.find("\"queued\":3")) << queued;
    EXPECT_NE(std::string::npos, queued.find("\"scheduled_ms\":70")) << queued;

    const char* const invalid[] = {
        "{\"session_id\":\"ses-1\",\"events\":[]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"action\":\"drag\"}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"action\":\"move\",\"dx\":40000}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"action\":\"move\",\"dx\":1.5}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"action\":\"move\",\"button\":\"left\"}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"action\":\"press\",\"dx\":1}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"action\":\"press\",\"button\":\"fourth\"}]}",
        "{\"session_id\":\"ses-1\",\"events\":[{\"action\":\"press\",\"hold_ms\":5}]}",
    };
    for (std::size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        const char* const params = invalid[index];
        const std::string response = server.HandleJsonRpc(
                "{\"jsonrpc\":\"2.0\",\"id\":\"bad-mouse-" + std::to_string(index) +
                "\",\"method\":\"input.mouse\",\"params\":" + params + "}");
        EXPECT_NE(std::string::npos, response.find("-32602")) << params << " -> " << response;
    }
}

TEST(AgentMachineState, SavesAndLoadsNamedStatesInTheWorkdir)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string saved = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"save\",\"method\":\"state.save\",\"params\":{\"session_id\":\"ses-1\",\"name\":\"entry-1.sav\"}}");
    EXPECT_NE(std::string::npos, saved.find("tests/agent/runtime/entry-1.sav\"")) << saved;
    EXPECT_NE(std::string::npos, saved.find("\"loaded\":false")) << saved;

    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"missing\",\"method\":\"state.load\",\"params\":{\"session_id\":\"ses-1\",\"name\":\"none.sav\"}}")
            .find("No such state file")) ;

    const char* const invalid[] = {"../up.sav", "a/b.sav", "x.txt", ".sav", "a.sav.sav", "sp ace.sav"};
    for (std::size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        const std::string response = server.HandleJsonRpc(
                "{\"jsonrpc\":\"2.0\",\"id\":\"bad-state-" + std::to_string(index) +
                "\",\"method\":\"state.save\",\"params\":{\"session_id\":\"ses-1\",\"name\":\"" + invalid[index] + "\"}}");
        EXPECT_NE(std::string::npos, response.find("-32602")) << invalid[index] << " -> " << response;
    }
}

TEST(AgentBreakpoints, CreatesAndListsInterruptBreakpoints)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string any = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"int-any\",\"method\":\"breakpoints.create\",\"params\":"
            "{\"session_id\":\"ses-1\",\"kind\":\"interrupt\",\"interrupt\":33}}");
    EXPECT_NE(std::string::npos, any.find("\"kind\":\"interrupt\"")) << any;
    EXPECT_NE(std::string::npos, any.find("\"interrupt\":33")) << any;
    EXPECT_NE(std::string::npos, any.find("\"ah\":null")) << any;
    EXPECT_EQ(std::string::npos, any.find("\"address\"")) << any;

    const std::string filtered = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"int-ah\",\"method\":\"breakpoints.create\",\"params\":"
            "{\"session_id\":\"ses-1\",\"kind\":\"interrupt\",\"interrupt\":49,\"ah\":5,\"al\":1,\"once\":true}}");
    EXPECT_NE(std::string::npos, filtered.find("\"ah\":5")) << filtered;
    EXPECT_NE(std::string::npos, filtered.find("\"al\":1")) << filtered;

    const std::string listed = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"int-list\",\"method\":\"breakpoints.list\",\"params\":{\"session_id\":\"ses-1\"}}");
    EXPECT_NE(std::string::npos, listed.find("\"interrupt\":33")) << listed;
    EXPECT_NE(std::string::npos, listed.find("\"interrupt\":49")) << listed;

    const char* const invalid[] = {
        "\"interrupt\":256", "\"interrupt\":-1", "\"interrupt\":\"21\"", "\"ah\":1", "\"interrupt\":33,\"al\":300"};
    for (std::size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        const std::string response = server.HandleJsonRpc(
                "{\"jsonrpc\":\"2.0\",\"id\":\"bad-int-" + std::to_string(index) +
                "\",\"method\":\"breakpoints.create\",\"params\":{\"session_id\":\"ses-1\",\"kind\":\"interrupt\"," +
                invalid[index] + "}}");
        EXPECT_NE(std::string::npos, response.find("-32602")) << invalid[index] << " -> " << response;
    }
}

TEST(AgentVideo, CapturesVideoStateAndMemory)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string all = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"video-all\",\"method\":\"video.capture\",\"params\":{\"session_id\":\"ses-1\"}}");
    EXPECT_NE(std::string::npos, all.find("\"mode_name\":\"VGA\"")) << all;
    EXPECT_NE(std::string::npos, all.find("\"width\":320")) << all;
    EXPECT_NE(std::string::npos, all.find("\"memory_base64\":\"AQIDBA==\"")) << all;   // 01 02 03 04
    EXPECT_NE(std::string::npos, all.find("\"dac_rgb_base64\":\"AAAAAQEB")) << all;    // 00 00 00 01 01 01

    const std::string part = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"video-part\",\"method\":\"video.capture\",\"params\":"
            "{\"session_id\":\"ses-1\",\"offset\":2,\"length\":1}}");
    EXPECT_NE(std::string::npos, part.find("\"memory_base64\":\"Aw==\"")) << part;    // 03
    EXPECT_NE(std::string::npos, part.find("\"memory_offset\":2")) << part;

    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"video-big\",\"method\":\"video.capture\",\"params\":"
            "{\"session_id\":\"ses-1\",\"length\":4194305}}").find("-32602"));
    EXPECT_NE(std::string::npos, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"video-far\",\"method\":\"video.capture\",\"params\":"
            "{\"session_id\":\"ses-1\",\"offset\":9}}").find("beyond the video memory"));
}

TEST(AgentRegisters, WritesRegistersAllOrNothing)
{
    dosbox_agent::AgentServer server;
    std::string error;
    ASSERT_TRUE(server.StartForTest(MakeTestConfig(), &error)) << error;
    StartFixtureSession(&server);

    const std::string written = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"regs-1\",\"method\":\"state.set_registers\",\"params\":"
            "{\"session_id\":\"ses-1\",\"registers\":{\"EAX\":\"0x12345678\",\"eip\":256,\"flags\":\"0x202\",\"ds\":\"0x1234\"}}}");
    EXPECT_NE(std::string::npos, written.find("\"eax\":\"0x12345678\"")) << written;
    EXPECT_NE(std::string::npos, written.find("\"instruction_pointer\":\"0x00000100\"")) << written;
    EXPECT_NE(std::string::npos, written.find("\"flags\":\"0x00000202\"")) << written;
    EXPECT_NE(std::string::npos, written.find("\"ds\":\"0x1234\"")) << written;

    /* the same request id and payload answers again without writing twice; a failed selector changes nothing */
    EXPECT_EQ(written, server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"regs-1\",\"method\":\"state.set_registers\",\"params\":"
            "{\"session_id\":\"ses-1\",\"registers\":{\"EAX\":\"0x12345678\",\"eip\":256,\"flags\":\"0x202\",\"ds\":\"0x1234\"}}}"));
    const std::string failed = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"regs-2\",\"method\":\"state.set_registers\",\"params\":"
            "{\"session_id\":\"ses-1\",\"registers\":{\"eax\":1,\"cs\":\"0xdead\"}}}");
    EXPECT_NE(std::string::npos, failed.find("does not name a code segment")) << failed;
    const std::string again = server.HandleJsonRpc(
            "{\"jsonrpc\":\"2.0\",\"id\":\"regs-3\",\"method\":\"state.set_registers\",\"params\":"
            "{\"session_id\":\"ses-1\",\"registers\":{\"esp\":\"0xfffe\"}}}");
    EXPECT_NE(std::string::npos, again.find("\"eax\":\"0x12345678\"")) << again;
    EXPECT_NE(std::string::npos, again.find("\"esp\":\"0x0000FFFE\"")) << again;

    const char* const invalid[] = {
        "{\"session_id\":\"ses-1\"}",
        "{\"session_id\":\"ses-1\",\"registers\":{}}",
        "{\"session_id\":\"ses-1\",\"registers\":{\"ax\":1}}",
        "{\"session_id\":\"ses-1\",\"registers\":{\"ds\":65536}}",
        "{\"session_id\":\"ses-1\",\"registers\":{\"eax\":\"0x123456789\"}}",
        "{\"session_id\":\"ses-1\",\"registers\":{\"eax\":\"12\"}}",
        "{\"session_id\":\"ses-1\",\"registers\":{\"eax\":-1}}",
        "{\"session_id\":\"ses-1\",\"registers\":{\"eip\":1,\"instruction_pointer\":2}}",
    };
    for (std::size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        const std::string reply = server.HandleJsonRpc(
                std::string("{\"jsonrpc\":\"2.0\",\"id\":\"bad-") + std::to_string(index) +
                "\",\"method\":\"state.set_registers\",\"params\":" + invalid[index] + "}");
        EXPECT_NE(std::string::npos, reply.find("-32602")) << invalid[index] << " -> " << reply;
    }
}

} // namespace
#endif
