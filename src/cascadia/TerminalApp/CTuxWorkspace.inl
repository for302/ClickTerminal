// Included inside winrt::TerminalApp::implementation.
namespace Workspace = ::ClickTerminal::Workspace;

static std::filesystem::path WorkspacePath()
{
    const auto dir = ClickTerminal::CTuxSettings::GetDefaultDir();
    if (dir.empty()) throw winrt::hresult_error(E_FAIL);
    return std::filesystem::path{ dir } / L"workspace.json";
}

bool TerminalPage::_CTuxStartupRestoreEnabled() const
try
{
    return std::filesystem::exists(WorkspacePath().replace_extension(L".startup"));
}
catch (...) { return false; }

void TerminalPage::_CTuxToggleStartupRestore()
try
{
    const auto flag = WorkspacePath().replace_extension(L".startup");
    if (std::filesystem::exists(flag)) std::filesystem::remove(flag);
    else if (Workspace::Load(WorkspacePath()).isNull())
        _ShowControlNoticeDialog(L"시작 시 복원", L"먼저 현재 작업 환경을 저장하세요.");
    else
    {
        std::ofstream file{ flag };
        file << "1";
        file.close();
        if (!file) throw winrt::hresult_error(E_FAIL);
    }
}
catch (...) { _ShowControlNoticeDialog(L"시작 시 복원", L"설정을 저장할 수 없습니다."); }

void TerminalPage::_CTuxSaveWorkspace()
try
{
    Json::Value doc{ Json::objectValue };
    doc["version"] = 1;
    doc["tabs"] = Json::arrayValue;
    const auto focused = _GetFocusedTab();
    for (const auto& tab : _tabs)
    {
        const auto impl = _GetTabImpl(tab);
        if (!impl || !impl->GetRootPane()) continue;
        Json::Value record{ Json::objectValue };
        record["title"] = winrt::to_string(impl->GetTabText());
        record["selected"] = tab == focused;
        const auto overlay = _CTuxFindOverlay(tab);
        if (overlay)
        {
            record["rows"] = overlay->rows;
            record["cols"] = overlay->cols;
        }
        bool terminalOnly = true;
        impl->GetRootPane()->WalkTree([&](const std::shared_ptr<Pane>& pane) {
            Json::Value node{ Json::objectValue };
            node["split"] = static_cast<unsigned>(pane->CTuxSplit());
            if (pane->CTuxSplit() != SplitState::None) node["ratio"] = pane->CTuxRatio();
            else
            {
                const auto ctrl = pane->GetTerminalControl();
                if (!ctrl) { terminalOnly = false; return; }
                node["directory"] = winrt::to_string(ctrl.WorkingDirectory());
                node["active"] = pane == impl->GetActivePane();
                if (overlay)
                {
                    for (size_t i = 0; i < overlay->slotPanes.size(); ++i)
                    {
                        if (overlay->slotPanes[i].lock() != pane) continue;
                        if (i < overlay->slots.size())
                        {
                            const auto& slot = overlay->slots[i];
                            node["project"] = winrt::to_string(hstring{ slot.ProjectId });
                            node["row"] = slot.Row;
                            node["col"] = slot.Col;
                        }
                        if (i < overlay->nicknames.size()) node["nickname"] = winrt::to_string(hstring{ overlay->nicknames[i] });
                        break;
                    }
                }
                for (const auto& session : _ctuxSessions)
                {
                    if (session.pane.lock() != pane) continue;
                    if (!session.projectId.empty()) node["project"] = winrt::to_string(hstring{ session.projectId });
                    if (session.aiRunning && !Workspace::Resume(session.toolId, session.agentSession).empty())
                    {
                        node["tool"] = winrt::to_string(hstring{ session.toolId });
                        node["session"] = session.agentSession;
                    }
                    break;
                }
            }
            record["nodes"].append(std::move(node));
        });
        if (terminalOnly) doc["tabs"].append(std::move(record));
    }
    if (!Workspace::Save(WorkspacePath(), doc)) throw winrt::hresult_error(E_FAIL);
    _ShowControlNoticeDialog(L"작업 환경 저장", L"탭과 분할 배치를 저장했습니다. 복원하면 확인된 AI 세션도 이어서 엽니다.");
}
catch (...) { _ShowControlNoticeDialog(L"작업 환경 저장 실패", L"저장할 터미널과 설정 폴더를 확인하세요. 최대 64개 탭, 128개 창까지 지원합니다."); }

void TerminalPage::_CTuxRestoreWorkspace()
try
{
    const auto doc = Workspace::Load(WorkspacePath());
    if (doc.isNull())
    {
        _ShowControlNoticeDialog(L"작업 환경 복원", L"유효한 저장본이 없습니다. 먼저 작업 환경을 저장하세요.");
        return;
    }
    auto& pm = winrt::get_self<implementation::ProjectSidebar>(Sidebar())->ProjectManagerRef();
    winrt::TerminalApp::Tab selected{ nullptr };
    std::set<std::string> active;
    for (const auto& s : _ctuxSessions)
        if (s.aiRunning && !s.agentSession.empty()) active.insert(s.agentSession);
    for (const auto& record : doc["tabs"])
    {
        const auto& nodes = record["nodes"];
        std::vector<ClickTerminal::LayoutSlot> slots;
        std::vector<ClickTerminal::Project> projects;
        std::vector<std::weak_ptr<Pane>> panes;
        std::vector<const Json::Value*> leaves;
        Json::ArrayIndex index{};
        const auto build = [&](auto&& recurse) -> std::shared_ptr<Pane> {
            const auto& node = nodes[index++];
            const auto split = static_cast<SplitState>(node["split"].asUInt());
            if (split != SplitState::None)
            {
                auto first = recurse(recurse);
                auto second = recurse(recurse);
                return std::make_shared<Pane>(first, second, split, node["ratio"].asFloat());
            }

            const std::wstring projectId{ winrt::to_hstring(node["project"].asString()) };
            const auto project = pm.GetProjectById(projectId);
            Microsoft::Terminal::Settings::Model::NewTerminalArgs args;
            if (project)
            {
                projects.push_back(*project);
                args.TabTitle(hstring{ project->Name });
                if (!project->ColorScheme.empty()) args.ColorScheme(hstring{ project->ColorScheme });
            }
            std::error_code ec;
            auto directory = std::wstring{ winrt::to_hstring(node["directory"].asString()) };
            if (project) directory = project->FolderPath;
            if (std::filesystem::path{ directory }.is_absolute() && std::filesystem::is_directory(directory, ec))
                args.StartingDirectory(hstring{ directory });
            auto pane = _MakePane(args);
            if (!pane || !pane->GetTerminalControl()) throw winrt::hresult_error(E_FAIL);
            slots.push_back({ 0, static_cast<uint32_t>(panes.size()), project ? projectId : L"" });
            panes.emplace_back(pane);
            leaves.push_back(&node);
            return pane;
        };

        auto tree = build(build);
        const auto tab = _CreateNewTabFromPane(tree);
        if (!tab) throw winrt::hresult_error(E_FAIL);
        if (record["selected"] == true) selected = tab;
        const auto impl = _GetTabImpl(tab);
        const auto title = winrt::to_hstring(record["title"].asString());
        if (!title.empty()) impl->SetTabText(title);
        if (panes.size() > 1) impl->SetLayoutIcon();
        // Keep regular grid coordinates for the layout extension editor.
        // Irregular trees are still restored from their exact splits.
        const auto rows = record["rows"].isUInt() ? record["rows"].asUInt() : 0u;
        const auto cols = record["cols"].isUInt() ? record["cols"].asUInt() : 0u;
        bool grid = uint64_t{ rows } * cols == panes.size();
        std::set<uint32_t> occupied;
        for (size_t i = 0; grid && i < leaves.size(); ++i)
        {
            const auto& row = (*leaves[i])["row"];
            const auto& col = (*leaves[i])["col"];
            grid = row.isUInt() && col.isUInt() && row.asUInt() < rows && col.asUInt() < cols &&
                   occupied.insert(row.asUInt() * cols + col.asUInt()).second;
        }
        if (grid)
            for (size_t i = 0; i < leaves.size(); ++i)
            {
                slots[i].Row = (*leaves[i])["row"].asUInt();
                slots[i].Col = (*leaves[i])["col"].asUInt();
            }
        _CTuxSetTabOverlay(grid ? rows : 1u, grid ? cols : static_cast<uint32_t>(panes.size()), slots, projects, tab, panes);
        if (auto overlay = _CTuxFindOverlay(tab))
            for (size_t i = 0; i < leaves.size(); ++i)
                overlay->nicknames[i] = winrt::to_hstring((*leaves[i])["nickname"].asString());

        for (size_t i = 0; i < leaves.size(); ++i)
        {
            const auto& node = *leaves[i];
            const auto pane = panes[i].lock();
            if (!pane) continue;
            const std::wstring tool{ winrt::to_hstring(node["tool"].asString()) };
            const auto id = node["session"].asString();
            const auto command = Workspace::Resume(tool, id);
            const bool resume = !command.empty() && active.insert(id).second;
            _CTuxRegisterSession(slots[i].ProjectId, resume ? tool : L"", resume, true, tab, pane);
            if (resume) _CTuxSendWhenReady(pane->GetTerminalControl(), hstring{ command });
            if (node["active"] == true && pane->Id()) impl->FocusPane(*pane->Id());
        }
    }
    uint32_t index{};
    if (selected && _tabs.IndexOf(selected, index)) _SelectTab(index);
}
catch (...) { _ShowControlNoticeDialog(L"작업 환경 복원", L"일부 탭을 열지 못했습니다. 이미 열린 탭은 유지됩니다."); }
