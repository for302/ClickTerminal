#define NOMINMAX
#include <windows.h>
#include <cassert>
#include <iostream>
#include "../src/cascadia/TerminalApp/CTuxWorkspace.h"

int main()
{
    using namespace ClickTerminal::Workspace;
    const std::string id = "018aaa01-abcd-4000-9000-0123456789ab";
    for (const auto* tool : { L"claude", L"codex", L"gemini" })
    {
        assert(!Resume(tool, id).empty());
        assert(Resume(tool, "last").empty());
        assert(Resume(tool, id + ";exit").empty());
        assert(Resume(tool, id.substr(0, 35) + "\n").empty());
    }
    assert(Resume(L"not-a-tool", id).empty());
    Json::Value doc;
    doc["version"] = 1;
    Json::Value tab;
    tab["title"] = "테스트";
    for (const auto split : { 2, 2, 1, 0, 0, 1, 0, 0, 1, 0, 0 })
    {
        Json::Value node;
        node["split"] = split;
        if (split) node["ratio"] = 0.375;
        else node["session"] = id;
        tab["nodes"].append(node);
    }
    doc["tabs"].append(tab);
    assert(Valid(doc));
    const auto path = std::filesystem::temp_directory_path() / ("ctux-workspace-" + std::to_string(GetCurrentProcessId()) + ".json");
    assert(Save(path, doc));
    const auto roundtrip = Load(path);
    assert(roundtrip == doc);
    auto& nodes = doc["tabs"][0]["nodes"];
    nodes[0]["ratio"] = 1;
    assert(!Valid(doc));
    nodes[0]["ratio"] = 0.375;
    nodes.append(nodes[10]);
    assert(!Save(path, doc));
    assert(Load(path) == roundtrip);
    nodes.resize(10);
    assert(!Valid(doc));
    std::filesystem::remove(path);
    std::cout << "PASS: 3x2 splits, ratios, Unicode, malformed trees, atomic save and UUID resume\n";
}
