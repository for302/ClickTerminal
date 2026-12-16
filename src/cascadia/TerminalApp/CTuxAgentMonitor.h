#pragma once

#include "CTuxSessionView.h"
#include <filesystem>
#include <functional>
#include <string>
#include <json/json.h>
#include <wil/resource.h>
#include <wil/filesystem.h>
#include <winrt/base.h>

namespace ClickTerminal
{
    enum class AgentPhase { Unknown, Running, Attention, Idle, Exited, Error };

    struct AgentSnapshot
    {
        AgentPhase phase{ AgentPhase::Unknown };
        uint32_t used{};
        uint32_t total{};
        std::wstring tool;
        uint64_t revision{};
        std::string session;
    };

    // The native CLI can start long after a project drop (for example, after
    // the user presses Enter). Never infer it from the project, title or cwd.
    inline std::wstring_view AgentExecutable(const wchar_t* exe)
    {
        if (!_wcsicmp(exe, L"claude.exe")) return L"claude";
        if (!_wcsicmp(exe, L"codex.exe")) return L"codex";
        if (!_wcsicmp(exe, L"gemini.exe")) return L"gemini";
        return {};
    }

    inline uint64_t FileTicks(FILETIME t) noexcept
    {
        return (uint64_t{ t.dwHighDateTime } << 32) | t.dwLowDateTime;
    }

    inline uint64_t AgentStartTime(DWORD pid) noexcept
    {
        wil::unique_handle process{ OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) };
        FILETIME start{}, exit{}, kernel{}, user{};
        if (process && GetProcessTimes(process.get(), &start, &exit, &kernel, &user)) return FileTicks(start);
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        return FileTicks(now);
    }

    template<typename Session>
    bool ObserveAgent(Session& s, DWORD pid, std::wstring_view tool, uint64_t started)
    {
        if (pid == s.agentPid) return false;
        const bool replaced = s.agentPid != 0;
        s.agentPid = pid;
        s.agentStart = started;
        if (replaced)
        {
            s.agentSession.clear();
            s.sessionName.clear();
            s.aiRunning = false;
            s.state = AgentState::Shell;
            s.sawChild = false;
            s.used = s.total = 0;
        }
        if (!pid) return replaced;
        if (!tool.empty())
        {
            if (!s.aiRunning || s.toolId != tool) s.state = AgentState::Unknown;
            s.aiRunning = true;
            s.toolId = tool;
            s.sawChild = true;
            s.launched = GetTickCount64();
        }
        // Re-read the matching WT_SESSION snapshot, even if it arrived before
        // the process scan. The monitor excludes data older than this process.
        s.used = s.total = 0;
        return true;
    }

    template<typename Session>
    void ApplyAgentSnapshot(Session& s, const AgentSnapshot& event)
    {
        if (event.revision > s.revision && !event.tool.empty())
        {
            s.revision = event.revision;
            s.toolId = event.tool;
            if (!s.aiRunning) s.launched = GetTickCount64();
            s.aiRunning = event.phase != AgentPhase::Exited;
            if (!s.aiRunning) s.sawChild = false;
            s.used = s.total = 0;
            switch (event.phase)
            {
            case AgentPhase::Running: s.state = AgentState::Working; break;
            case AgentPhase::Attention: s.state = AgentState::Waiting; break;
            case AgentPhase::Idle: s.state = AgentState::Done; break;
            case AgentPhase::Exited: s.state = AgentState::Shell; break;
            case AgentPhase::Error: s.state = AgentState::Error; break;
            default: s.state = AgentState::Unknown; break;
            }
        }
        // Claude statusLine can operate independently of the lifecycle hooks.
        // A live launcher and a fresh .ctx are both required for this fallback.
        if (!s.aiRunning && s.agentPid && !event.revision && event.tool == L"claude" && event.total)
        {
            s.aiRunning = s.sawChild = true;
            s.toolId = event.tool;
            s.state = AgentState::Unknown;
            s.launched = GetTickCount64();
        }
        if (!s.aiRunning || (event.tool == s.toolId && !event.session.empty() && event.session != s.agentSession))
        {
            s.agentSession = s.aiRunning ? event.session : std::string{};
            s.sessionName.clear();
        }
        if (s.aiRunning && event.tool == s.toolId && event.total)
        {
            s.used = event.used;
            s.total = event.total;
        }
        else if (!s.aiRunning) s.used = s.total = 0;
    }

    class CTuxAgentMonitor
    {
    public:
        // Called on a worker thread. Capture weak references and dispatch to the UI.
        bool Start(std::function<void()> callback) noexcept
        {
            try
            {
                wchar_t profile[MAX_PATH]{};
                const auto length = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
                if (!length || length >= MAX_PATH || !callback) return false;
                _directory = std::filesystem::path{ profile } / L"AppData\\Local\\ClickTerminal\\agents";
                std::filesystem::create_directories(_directory);
                return SUCCEEDED(_reader.create(
                    _directory.c_str(), false, wil::FolderChangeEvents::FileName | wil::FolderChangeEvents::LastWriteTime,
                    [notify = std::move(callback)](wil::FolderChangeEvent, PCWSTR path) noexcept {
                        try
                        {
                            // Writer publishes complete snapshots via atomic rename.
                            if (!path || std::wstring_view{ path }.ends_with(L".json") || std::wstring_view{ path }.ends_with(L".ctx")) notify();
                        }
                        catch (...) {}
                    }));
            }
            catch (...) { return false; }
        }

        AgentSnapshot Read(const winrt::guid& id, uint64_t notBefore = 0) const noexcept
        {
            try
            {
                if (_directory.empty() || id == winrt::guid{}) return {};
                wchar_t guid[39]{};
                if (!StringFromGUID2(id, guid, 39)) return {};
                const std::wstring name{ guid + 1, 36 };
                const auto value = _readFile(_directory / (name + L".json"), notBefore);
                AgentSnapshot data;
                if (value["tool"] == "claude") data.tool = L"claude";
                else if (value["tool"] == "codex") data.tool = L"codex";
                else if (value["tool"] == "gemini") data.tool = L"gemini";
                if (value["revision"].isUInt64()) data.revision = value["revision"].asUInt64();
                if (value["session"].isString()) data.session = value["session"].asString();
                const auto& phase = value["phase"];
                if (phase == "running") data.phase = AgentPhase::Running;
                else if (phase == "attention") data.phase = AgentPhase::Attention;
                else if (phase == "idle") data.phase = AgentPhase::Idle;
                else if (phase == "exited") data.phase = AgentPhase::Exited;
                else if (phase == "error") data.phase = AgentPhase::Error;
                if (data.phase != AgentPhase::Exited && value["used"].isUInt() && value["total"].isUInt())
                {
                    data.used = value["used"].asUInt();
                    data.total = value["total"].asUInt();
                }
                if (data.phase != AgentPhase::Exited && (data.tool.empty() || data.tool == L"claude"))
                {
                    const auto ctx = _readFile(_directory / (name + L".ctx"), notBefore);
                    if (ctx["session"].isString() && !ctx["session"].asString().empty() &&
                        ctx["total"].isUInt() && ctx["total"].asUInt() && ctx["used"].isUInt() &&
                        (data.tool.empty() || ctx["session"] == value["session"]))
                    {
                        data.session = ctx["session"].asString();
                        data.total = ctx["total"].asUInt();
                        data.used = ctx["used"].asUInt();
                        data.tool = L"claude";
                    }
                }
                return data;
            }
            catch (...) { return {}; }
        }

    private:
        static Json::Value _readFile(const std::filesystem::path& path, uint64_t notBefore)
        {
            wil::unique_hfile file{ CreateFileW(path.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) };
            if (!file) return {};
            FILETIME written{};
            if (notBefore && (!GetFileTime(file.get(), nullptr, nullptr, &written) || FileTicks(written) < notBefore)) return {};
            char buffer[1024];
            DWORD count{};
            if (!ReadFile(file.get(), buffer, sizeof(buffer), &count, nullptr) || count == sizeof(buffer)) return {};
            Json::Value value;
            const auto reader = std::unique_ptr<Json::CharReader>{ Json::CharReaderBuilder{}.newCharReader() };
            if (!reader->parse(buffer, buffer + count, &value, nullptr) || !value.isObject()) return {};
            return value;
        }

        std::filesystem::path _directory;
        wil::unique_folder_change_reader_nothrow _reader;
    };
}
