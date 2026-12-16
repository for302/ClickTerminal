#pragma once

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
    };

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
                    _directory.c_str(), false, wil::FolderChangeEvents::FileName,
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

        AgentSnapshot Read(const winrt::guid& id) const noexcept
        {
            try
            {
                if (_directory.empty() || id == winrt::guid{}) return {};
                wchar_t guid[39]{};
                if (!StringFromGUID2(id, guid, 39)) return {};
                const std::wstring name{ guid + 1, 36 };
                const auto value = _readFile(_directory / (name + L".json"));
                AgentSnapshot data;
                if (value["tool"] == "claude") data.tool = L"claude";
                else if (value["tool"] == "codex") data.tool = L"codex";
                else if (value["tool"] == "gemini") data.tool = L"gemini";
                if (value["revision"].isUInt64()) data.revision = value["revision"].asUInt64();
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
                    const auto ctx = _readFile(_directory / (name + L".ctx"));
                    if (ctx["total"].isUInt() && ctx["used"].isUInt() &&
                        (data.tool.empty() || ctx["session"] == value["session"]))
                    {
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
        static Json::Value _readFile(const std::filesystem::path& path)
        {
            wil::unique_hfile file{ CreateFileW(path.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) };
            if (!file) return {};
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
