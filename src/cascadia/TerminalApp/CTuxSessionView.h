#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <functional>

namespace ClickTerminal
{
    enum class AgentState { Shell, Unknown, Working, Waiting, Done, Error };
    struct SessionView
    {
        std::wstring id, projectId, tool, nickname;
        AgentState state{ AgentState::Shell };
        bool aiRunning{};
        uint32_t used{}, total{};
        bool focused{};
        std::wstring shell, sessionName;
        bool operator==(const SessionView&) const = default;
    };
}
