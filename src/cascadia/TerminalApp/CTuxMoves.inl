// Included in TerminalPage's implementation namespace.
void TerminalPage::_CTuxWorkspaceMenu(const FrameworkElement& button)
{
    MenuFlyout menu;
    auto add = [&](const wchar_t* label, auto run) {
        MenuFlyoutItem item;
        item.Text(label);
        item.Click([weak = get_weak(), run](auto&&, auto&&) {
            if (auto page = weak.get()) run(*page);
        });
        menu.Items().Append(item);
    };
    add(L"현재 작업 환경 저장", [](TerminalPage& page) { page._CTuxSaveWorkspace(); });
    add(L"저장한 환경을 새 탭으로 복원", [](TerminalPage& page) { page._CTuxRestoreWorkspace(); });
    add(_CTuxStartupRestoreEnabled() ? L"✓ 시작할 때 복원" : L"시작할 때 복원", [](TerminalPage& page) { page._CTuxToggleStartupRestore(); });
    menu.Items().Append(MenuFlyoutSeparator{});
    add(L"여러 AI에 메시지 보내기…", [](TerminalPage& page) { page._CTuxSendToAgents(); });
    add(_ctuxNotificationsEnabled ? L"✓ AI 완료·응답 알림" : L"AI 완료·응답 알림", [](TerminalPage& page) {
        page._ctuxNotificationsEnabled = !page._ctuxNotificationsEnabled;
    });
    menu.ShowAt(button);
}

void TerminalPage::_CTuxRenameSession(const std::wstring& id, const std::wstring& name)
{
    for (const auto& s : _ctuxSessions)
    {
        if (std::wstring{ winrt::to_hstring(s.connectionId) } != id) continue;
        const auto pane = s.pane.lock();
        const auto tab = s.tab.get();
        if (!pane || !tab) return;
        if (auto overlay = _CTuxFindOverlay(tab))
        {
            for (size_t i = 0; i < overlay->slotPanes.size() && i < overlay->nicknames.size(); ++i)
            {
                if (overlay->slotPanes[i].lock() != pane) continue;
                overlay->nicknames[i] = name;
                _CTuxRepositionOverlay(*overlay);
                _CTuxRefreshSessions();
                return;
            }
        }
    }
}

safe_void_coroutine TerminalPage::_CTuxCloseSession(std::wstring id)
try
{
    auto weak = get_weak();
    ContentDialog dialog;
    dialog.XamlRoot(XamlRoot());
    dialog.Title(winrt::box_value(L"터미널을 닫을까요?"));
    dialog.Content(winrt::box_value(L"이 창에서 실행 중인 프로그램과 AI 작업이 종료될 수 있습니다."));
    dialog.PrimaryButtonText(L"닫기");
    dialog.CloseButtonText(L"취소");
    dialog.DefaultButton(ContentDialogButton::Close);
    if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) co_return;
    if (auto page = weak.get())
    {
        page->_CTuxFocusSession(id);
        const auto tab = page->_GetFocusedTabImpl();
        const auto pane = tab ? tab->GetActivePane() : nullptr;
        const auto control = pane ? pane->GetTerminalControl() : nullptr;
        if (control && control.Connection() && std::wstring{ winrt::to_hstring(control.Connection().SessionId()) } == id)
            page->_CloseFocusedPane();
    }
}
catch (...) { CTuxLog(L"[CTux] close dialog unavailable"); }

void TerminalPage::_CTuxMoveSession(const std::wstring& id, const winrt::TerminalApp::Tab& destination,
                                    const TermControl& target, SplitDirection direction)
{
    // Pane objects can change when their sibling is detached. Resolve by the
    // connection, and retain the actual controls until the move is complete.
    winrt::TerminalApp::Tab origin{ nullptr };
    std::shared_ptr<Pane> source;
    for (const auto& item : _tabs)
    {
        const auto impl = _GetTabImpl(item);
        if (!impl || !impl->GetRootPane()) continue;
        source = impl->GetRootPane()->_FindPane([&](const auto& leaf) {
            const auto c = leaf->GetTerminalControl();
            return c && c.Connection() && std::wstring{ winrt::to_hstring(c.Connection().SessionId()) } == id;
        });
        if (source) { origin = item; break; }
    }
    if (!origin || !source) return;
    const auto from = _GetTabImpl(origin);
    uint32_t index{};
    if (destination && !_tabs.IndexOf(destination, index)) return;
    const auto to = destination ? _GetTabImpl(destination) : winrt::com_ptr<Tab>{};
    if (from->IsZoomed() || (destination && (!to || !to->GetRootPane() || to->IsZoomed()))) return;
    if (!destination && from->GetLeafPaneCount() == 1)
    {
        _ShowControlNoticeDialog(L"새 탭으로 이동", L"이미 이 터미널만 있는 탭입니다.");
        return;
    }
    if (origin == destination && (!target || target == source->GetTerminalControl())) return;
    if (target && (!to || !to->GetRootPane()->_FindPane([&](const auto& p) { return p->GetTerminalControl() == target; }))) return;
    if (to && to->TabStatus().IsInputBroadcastActive())
    {
        _ShowControlNoticeDialog(L"이동할 수 없음", L"대상 탭의 입력 브로드캐스트를 먼저 해제하세요.");
        return;
    }

    struct Meta { std::wstring project, nickname; };
    std::unordered_map<winrt::guid, Meta> metadata;
    for (const auto& overlay : _ctuxTabOverlays)
    {
        const auto owner = overlay.tab.get();
        if (!owner || (owner != origin && owner != destination)) continue;
        for (size_t i = 0; i < overlay.slotPanes.size() && i < overlay.slots.size(); ++i)
        {
            const auto p = overlay.slotPanes[i].lock();
            const auto ctrl = p ? p->GetTerminalControl() : nullptr;
            if (ctrl && ctrl.Connection())
                metadata[ctrl.Connection().SessionId()] = { overlay.slots[i].ProjectId, i < overlay.nicknames.size() ? overlay.nicknames[i] : L"" };
        }
    }
    // Detaching a tab's last pane may synchronously remove its session from
    // the sidebar. Keep its metadata until the destination owns the connection.
    std::optional<CTuxPaneSession> saved;
    for (const auto& session : _ctuxSessions)
        if (std::wstring{ winrt::to_hstring(session.connectionId) } == id) saved = session;
    from->CTuxActivatePane(source);
    auto moving = from->DetachPane();
    if (!moving) return;
    auto finalTab = destination;
    if (to)
    {
        if (target)
        {
            const auto leaf = to->GetRootPane()->_FindPane([&](const auto& p) { return p->GetTerminalControl() == target; });
            if (leaf) to->CTuxActivatePane(leaf);
            else direction = SplitDirection::Automatic;
        }
        to->AttachPane(moving, direction);
        if (origin != destination) _SetFocusedTab(destination);
        if (const auto pid = moving->Id()) to->FocusPane(*pid);
    }
    else finalTab = _CreateNewTabFromPane(moving);

    if (saved && finalTab && std::none_of(_ctuxSessions.begin(), _ctuxSessions.end(),
                                          [&](const auto& s) { return s.connectionId == saved->connectionId; }))
    {
        saved->tab = winrt::make_weak(finalTab);
        saved->pane = moving;
        _ctuxSessions.push_back(std::move(*saved));
    }

    const auto rebuild = [&](const winrt::TerminalApp::Tab& tab) {
        if (!tab) return;
        const auto impl = _GetTabImpl(tab);
        if (!impl || !impl->GetRootPane()) return;
        std::vector<ClickTerminal::LayoutSlot> slots;
        std::vector<std::weak_ptr<Pane>> panes;
        std::vector<ClickTerminal::Project> projects;
        std::vector<std::wstring> names;
        auto& pm = winrt::get_self<implementation::ProjectSidebar>(Sidebar())->ProjectManagerRef();
        impl->GetRootPane()->WalkTree([&](const auto& leaf) {
            const auto c = leaf->GetTerminalControl();
            if (!c || !c.Connection()) return;
            const auto cid = c.Connection().SessionId();
            auto& meta = metadata[cid];
            for (auto& s : _ctuxSessions)
                if (s.connectionId == cid)
                {
                    s.tab = winrt::make_weak(tab);
                    s.pane = leaf;
                    if (!s.projectId.empty()) meta.project = s.projectId;
                }
            if (auto project = pm.GetProjectById(meta.project)) projects.push_back(*project);
            slots.push_back({ 0, static_cast<uint32_t>(slots.size()), meta.project });
            names.push_back(meta.nickname);
            panes.emplace_back(leaf);
        });
        if (slots.empty()) return;
        _CTuxSetTabOverlay(1, static_cast<uint32_t>(slots.size()), slots, projects, tab, panes);
        if (auto overlay = _CTuxFindOverlay(tab)) overlay->nicknames = std::move(names);
    };
    if (origin != finalTab && from->GetRootPane()) rebuild(origin);
    rebuild(finalTab);
    _CTuxRefreshSessions();
}
