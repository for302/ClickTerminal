#define NOMINMAX
#include <windows.h>
#include <winrt/base.h>
#include <cassert>
#include <fstream>
#include <iostream>
#include "../src/cascadia/TerminalApp/CTuxAgentMonitor.h"

using namespace ClickTerminal;
struct Session
{
    DWORD agentPid{};
    uint64_t agentStart{}, launched{}, revision{};
    bool aiRunning{}, sawChild{};
    std::wstring toolId;
    AgentState state{ AgentState::Shell };
    uint32_t used{}, total{};
};

int main(int argc, char** argv)
{
    namespace fs = std::filesystem;
    if (argc == 2 && std::string_view{ argv[1] } == "--local")
    {
        // Optional: replay current statusLine files without logging IDs or usage.
        wchar_t home[MAX_PATH]{};
        const auto n = GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH);
        if (!n || n >= MAX_PATH) return 1;
        const auto agents = fs::path{ home } / L"AppData\\Local\\ClickTerminal\\agents";
        CTuxAgentMonitor reader;
        if (!fs::exists(agents) || !reader.Start([] {})) return 1;
        int count = 0;
        for (const auto& file : fs::directory_iterator(agents))
        {
            if (file.path().extension() != L".ctx" || file.path().stem().wstring().size() != 36) continue;
            const winrt::guid cid{ file.path().stem().wstring() };
            const auto sample = reader.Read(cid);
            if (sample.revision || !sample.total) continue;
            Session replay;
            ObserveAgent(replay, 1, L"claude", 1);
            ApplyAgentSnapshot(replay, sample);
            if (!replay.aiRunning || replay.toolId != L"claude" || replay.total != sample.total || replay.used != sample.used) return 1;
            ++count;
        }
        std::cout << "Local context-only files matched by WT_SESSION: " << count << '\n';
        return count ? 0 : 1;
    }
    const auto profile = fs::temp_directory_path() / (L"ctux-monitor-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(profile)) return 1;
    const auto cleanup = wil::scope_exit([&] { fs::remove_all(profile); });
    if (!SetEnvironmentVariableW(L"USERPROFILE", profile.c_str())) return 1;
    CTuxAgentMonitor monitor;
    if (!monitor.Start([] {})) return 1;
    const auto dir = profile / L"AppData\\Local\\ClickTerminal\\agents";
    const winrt::guid id{ L"018aaa01-abcd-4000-9000-0123456789ab" };
    const auto ctx = dir / "018aaa01-abcd-4000-9000-0123456789ab.ctx";
    const auto hook = dir / "018aaa01-abcd-4000-9000-0123456789ab.json";
    const auto started = AgentStartTime(GetCurrentProcessId());
    assert(started > 0);
    assert(AgentExecutable(L"node.exe").empty());
    assert(AgentExecutable(L"Claude.EXE") == L"claude");
    Session s;
    assert(ObserveAgent(s, 42, AgentExecutable(L"claude.exe"), started));
    assert(s.aiRunning && s.toolId == L"claude" && !s.total);
    std::ofstream(ctx) << R"({"session":"a","used":35000,"total":100000})";
    ApplyAgentSnapshot(s, monitor.Read(id, started));
    assert(s.aiRunning && s.used == 35000 && s.total == 100000);
    const winrt::guid other{ L"018aaa02-abcd-4000-9000-0123456789ab" };
    assert(monitor.Read(other).total == 0);
    Session wrapper;
    ObserveAgent(wrapper, 44, {}, started);
    assert(!wrapper.aiRunning);
    ApplyAgentSnapshot(wrapper, monitor.Read(id, started));
    assert(wrapper.aiRunning && wrapper.toolId == L"claude" && wrapper.used == 35000);
    ObserveAgent(s, 0, {}, 0);
    ApplyAgentSnapshot(s, monitor.Read(id));
    assert(!s.aiRunning && !s.total && s.state == AgentState::Shell);
    ObserveAgent(s, 43, L"claude", UINT64_MAX);
    ApplyAgentSnapshot(s, monitor.Read(id, s.agentStart));
    assert(s.aiRunning && s.total == 0);
    std::ofstream(hook) << R"({"session":"b","tool":"claude","phase":"attention","revision":1})";
    ApplyAgentSnapshot(s, monitor.Read(id));
    assert(s.state == AgentState::Waiting && !s.total);
    std::ofstream(ctx) << R"({"session":"b","used":0,"total":200000})";
    ApplyAgentSnapshot(s, monitor.Read(id));
    assert(s.state == AgentState::Waiting && s.total == 200000 && !s.used);
    std::ofstream(hook) << R"({"session":"b","tool":"claude","phase":"exited","revision":2})";
    ApplyAgentSnapshot(s, monitor.Read(id));
    assert(!s.aiRunning && !s.total);
    std::cout << "PASS: manual Claude, status-only, late usage, wrapper, isolated panes, restart, session mismatch, exit\n";
}
