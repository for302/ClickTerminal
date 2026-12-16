#define NOMINMAX
#include <windows.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <cassert>
#include <iostream>
#include "../src/cascadia/TerminalApp/CTuxActions.h"

using namespace ClickTerminal;

int main()
{
    SessionView before, after;
    before.id = after.id = L"A";
    before.tool = after.tool = L"codex";
    before.aiRunning = after.aiRunning = true;
    before.state = AgentState::Working;
    after.state = AgentState::Done;
    assert(Actions::Alert(before, after));
    assert(!Actions::Alert(after, after));
    after.id = L"B";
    assert(!Actions::Alert(before, after));
    after.id = L"A";
    after.state = AgentState::Waiting;
    assert(Actions::Alert(before, after));
    after.nickname = L"교안";
    after.sessionName = L"original";
    assert(Actions::Label(after) == L"Codex · 교안");
    assert(Actions::ValidPrompt(L"프로젝트 구조 정리"));
    for (auto s : { L"", L"!shell", L" /exit", L"two\nlines", L"\x1b[200~", L"ask\r" })
        assert(!Actions::ValidPrompt(s));
    assert(!Actions::ValidPrompt(std::wstring(2049, L'a')));
    assert(!Actions::Live(GetCurrentProcessId(), AgentStartTime(GetCurrentProcessId()), L"claude"));
    std::cout << "PASS: alert transitions, isolation, nickname, prompt checks and process rejection\n";
}
