#pragma once
#include "CTuxAgentMonitor.h"
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.Data.Xml.Dom.h>

namespace ClickTerminal::Actions
{
    inline bool Alert(const SessionView& before, const SessionView& next)
    {
        if (before.id != next.id || before.tool != next.tool || !before.aiRunning || !next.aiRunning ||
            before.state == next.state) return false;
        return next.state == AgentState::Waiting ||
               (next.state == AgentState::Done && (before.state == AgentState::Working || before.state == AgentState::Waiting));
    }

    inline bool ValidPrompt(std::wstring_view prompt)
    {
        if (prompt.size() > 2048) return false;
        const auto start = prompt.find_first_not_of(L" \u3000");
        if (start == prompt.npos || prompt[start] == L'!' || prompt[start] == L'/') return false;
        for (auto c : prompt)
            if (c < 32 || (c >= 127 && c <= 159) || c == 0x2028 || c == 0x2029) return false;
        return true;
    }

    // Check the exact process, not just the command configured on the project.
    // Node launchers require corroboration from a session-specific CLI hook.
    inline bool Live(DWORD pid, uint64_t start, const std::wstring& tool)
    {
        if (!pid || !start || (tool != L"claude" && tool != L"codex" && tool != L"gemini")) return false;
        wil::unique_handle process{ OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid) };
        FILETIME created{}, exited{}, kernel{}, user{};
        wchar_t path[4096]{};
        DWORD size = ARRAYSIZE(path);
        if (!process || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT ||
            !GetProcessTimes(process.get(), &created, &exited, &kernel, &user) || FileTicks(created) != start ||
            !QueryFullProcessImageNameW(process.get(), 0, path, &size)) return false;
        const auto slash = wcsrchr(path, L'\\');
        const auto exe = slash ? slash + 1 : path;
        return AgentExecutable(exe) == tool || !_wcsicmp(exe, L"node.exe");
    }

    inline std::wstring Label(const SessionView& view)
    {
        std::wstring label = view.tool == L"claude" ? L"Claude Code" : view.tool == L"codex" ? L"Codex" : L"Gemini";
        if (!view.nickname.empty()) label += L" · " + view.nickname;
        else if (!view.sessionName.empty()) label += L" · " + view.sessionName;
        return label;
    }
}
