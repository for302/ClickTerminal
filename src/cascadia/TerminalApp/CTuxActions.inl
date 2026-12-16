    // Included inside winrt::TerminalApp::implementation.
    void TerminalPage::_CTuxNotifyChanges(const std::vector<ClickTerminal::SessionView>& views)
    try
    {
        if (!_ctuxNotificationsEnabled || _ctuxViews.empty()) return;
        using namespace Windows::UI::Notifications;
        for (const auto& view : views)
        {
            const auto old = std::find_if(_ctuxViews.begin(), _ctuxViews.end(), [&](const auto& v) { return v.id == view.id; });
            if (old == _ctuxViews.end() || !ClickTerminal::Actions::Alert(*old, view)) continue;
            const auto waiting = view.state == ClickTerminal::AgentState::Waiting;
            const auto title = waiting ? L"AI 응답 필요" : L"AI 작업 완료";
            auto activate = [weak = get_weak(), id = view.id] {
                if (auto page = weak.get())
                {
                    if (page->_hostingHwnd)
                    {
                        const auto hwnd = *page->_hostingHwnd;
                        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
                        SetForegroundWindow(hwnd);
                    }
                    page->_CTuxFocusSession(id);
                }
            };

            // Keep a short-lived clickable in-app fallback. Do not put project
            // names, prompts or AI responses on the Windows lock screen.
            auto root = Root();
            auto stack = root.FindName(L"CTuxAlerts").try_as<WUX::Controls::StackPanel>();
            if (!stack)
            {
                stack = WUX::Controls::StackPanel{};
                stack.Name(L"CTuxAlerts");
                stack.HorizontalAlignment(HorizontalAlignment::Right);
                stack.VerticalAlignment(VerticalAlignment::Bottom);
                stack.Margin({ 12, 12, 12, 12 });
                stack.Spacing(4);
                WUX::Controls::Grid::SetRow(stack, 2);
                root.Children().Append(stack);
            }
            auto children = stack.Children();
            if (children.Size() >= 3) children.RemoveAt(0);
            WUX::Controls::Button banner;
            banner.MaxWidth(380);
            banner.HorizontalAlignment(HorizontalAlignment::Right);
            banner.Background(SolidColorBrush{ Windows::UI::Color{ 250, 32, 38, 54 } });
            WUX::Controls::TextBlock text;
            text.Foreground(SolidColorBrush{ waiting ? Windows::UI::Color{ 255, 255, 204, 125 } : Windows::UI::Color{ 255, 145, 227, 193 } });
            text.Text(hstring{ std::wstring{ title } + L"  ·  " + ClickTerminal::Actions::Label(view) });
            text.TextTrimming(WUX::TextTrimming::CharacterEllipsis);
            banner.Content(text);
            auto remove = [children](const WUX::UIElement& item) {
                uint32_t index{};
                if (children.IndexOf(item, index)) children.RemoveAt(index);
            };
            banner.Click([activate, weakStack = winrt::make_weak(stack)](const auto& sender, const auto&) {
                if (auto panel = weakStack.get())
                {
                    uint32_t index{};
                    if (panel.Children().IndexOf(sender.template as<WUX::UIElement>(), index)) panel.Children().RemoveAt(index);
                }
                activate();
            });
            children.Append(banner);
            DispatcherTimer expiry;
            expiry.Interval(std::chrono::seconds(7));
            auto token = std::make_shared<winrt::event_token>();
            *token = expiry.Tick([expiry, token, remove, banner](auto&&, auto&&) {
                expiry.Stop();
                expiry.Tick(*token);
                remove(banner);
            });
            expiry.Start();

            if (_hostingHwnd && GetForegroundWindow() == *_hostingHwnd) continue;
            try
            {
                auto notifier = ToastNotificationManager::CreateToastNotifier();
                if (notifier.Setting() != NotificationSetting::Enabled) continue;
                auto xml = ToastNotificationManager::GetTemplateContent(ToastTemplateType::ToastText02);
                auto lines = xml.GetElementsByTagName(L"text");
                lines.Item(0).AppendChild(xml.CreateTextNode(title));
                lines.Item(1).AppendChild(xml.CreateTextNode(view.tool == L"claude" ? L"Claude Code" : view.tool == L"codex" ? L"Codex" : L"Gemini"));
                ToastNotification toast{ xml };
                toast.Activated([activate, dispatcher = Dispatcher()](auto&&, auto&&) {
                    try { dispatcher.RunAsync(CoreDispatcherPriority::Normal, [activate] { activate(); }); }
                    catch (...) {} // Window already closed.
                });
                notifier.Show(toast);
            }
            catch (...) {} // Unpackaged or notifications unavailable.
        }
    }
    catch (...) {} // Never interrupt the normal session refresh.

    safe_void_coroutine TerminalPage::_CTuxSendToAgents()
    {
        auto lifetime = get_strong();
        try
        {
            using namespace ClickTerminal;
            struct Target
            {
                winrt::guid connection;
                DWORD pid;
                uint64_t start;
                std::string session;
                std::wstring tool;
                WUX::Controls::CheckBox check;
            };
            // Bind each choice to a process lifetime AND a hook session. Recheck
            // at send time even if the UI hasn't ticked since the dialog opened.
            auto resolve = [this](const Target& t) -> TermControl {
                for (const auto& s : _ctuxSessions)
                {
                    if (s.connectionId != t.connection || !s.aiRunning || !s.agentPid || s.agentPid != t.pid ||
                        s.agentStart != t.start || t.session.empty() || s.agentSession != t.session ||
                        s.toolId != t.tool || !_ctuxMonitor) continue;
                    const auto pane = s.pane.lock();
                    const auto tab = s.tab.get();
                    if (!pane || !tab || tab.TabStatus().IsInputBroadcastActive()) return nullptr;
                    auto ctrl = pane->GetTerminalControl();
                    if (!ctrl || ctrl.ReadOnly() || !ctrl.Connection() || ctrl.Connection().SessionId() != t.connection ||
                        ctrl.ConnectionState() != ConnectionState::Connected) return nullptr;
                    const auto event = _ctuxMonitor->Read(t.connection, t.start);
                    if (event.tool != t.tool || event.session != t.session || !event.revision ||
                        (event.phase != AgentPhase::Idle && event.phase != AgentPhase::Unknown) ||
                        !Actions::Live(t.pid, t.start, t.tool)) return nullptr;
                    return ctrl;
                }
                return nullptr;
            };

            WUX::Controls::StackPanel body;
            body.Spacing(8);
            WUX::Controls::TextBlock help;
            help.Text(L"전송할 세션을 선택하세요. 작성 중인 입력이 없는지 확인하세요. 작업 중이거나 승인을 기다리는 세션은 제외됩니다.");
            help.TextWrapping(WUX::TextWrapping::Wrap);
            body.Children().Append(help);
            WUX::Controls::StackPanel list;
            std::vector<Target> targets;
            size_t index = 0;
            auto& pm = winrt::get_self<implementation::ProjectSidebar>(Sidebar())->ProjectManagerRef();
            for (const auto& s : _ctuxSessions)
            {
                if (!s.aiRunning) continue;
                Target t{ s.connectionId, s.agentPid, s.agentStart, s.agentSession, s.toolId, {} };
                if (!resolve(t)) continue;
                const auto view = std::find_if(_ctuxViews.begin(), _ctuxViews.end(), [&](const auto& v) {
                    return v.id == std::wstring{ winrt::to_hstring(t.connection) };
                });
                if (view == _ctuxViews.end()) continue;
                std::wstring label = std::to_wstring(++index) + L"  ";
                if (const auto project = pm.GetProjectById(s.projectId)) label += project->Name + L" / ";
                label += Actions::Label(*view);
                t.check.Content(winrt::box_value(hstring{ label }));
                list.Children().Append(t.check);
                targets.emplace_back(std::move(t));
            }
            if (targets.empty())
            {
                _ShowControlNoticeDialog(L"AI 일괄 전송", L"전송할 수 있는 세션이 없습니다. CLI 훅 연결과 작업 상태를 확인하고 탭의 입력 브로드캐스트를 꺼 주세요.");
                co_return;
            }
            WUX::Controls::ScrollViewer scroll;
            scroll.MaxHeight(220);
            scroll.Content(list);
            body.Children().Append(scroll);
            WUX::Controls::TextBox prompt;
            prompt.MaxLength(2048);
            prompt.PlaceholderText(L"선택한 AI에 보낼 한 줄 질문");
            body.Children().Append(prompt);
            WUX::Controls::ContentDialog dialog;
            dialog.XamlRoot(XamlRoot());
            dialog.Title(winrt::box_value(L"AI 일괄 전송"));
            dialog.Content(body);
            dialog.PrimaryButtonText(L"선택한 세션에 전송");
            dialog.CloseButtonText(L"취소");
            dialog.IsPrimaryButtonEnabled(false);
            auto update = [weakDialog = winrt::make_weak(dialog), weakPrompt = winrt::make_weak(prompt), weakList = winrt::make_weak(list)](auto&&, auto&&) {
                auto d = weakDialog.get();
                auto box = weakPrompt.get();
                auto panel = weakList.get();
                if (!d || !box || !panel) return;
                bool selected = false;
                for (const auto& child : panel.Children())
                    if (auto choice = child.template as<WUX::Controls::CheckBox>().IsChecked(); choice && choice.Value()) selected = true;
                d.IsPrimaryButtonEnabled(selected && Actions::ValidPrompt(box.Text()));
            };
            prompt.TextChanged(update);
            for (const auto& t : targets)
            {
                t.check.Checked(update);
                t.check.Unchecked(update);
            }
            if (co_await dialog.ShowAsync() != WUX::Controls::ContentDialogResult::Primary) co_return;
            const auto value = prompt.Text();
            if (!Actions::ValidPrompt(value)) co_return;
            const auto input = std::wstring{ value } + L"\r";
            size_t sent{}, skipped{};
            for (const auto& t : targets)
            {
                const auto checked = t.check.IsChecked();
                if (!checked || !checked.Value()) continue;
                try
                {
                    if (auto ctrl = resolve(t))
                    {
                        // Avoid TermControl::SendInput's StringSent broadcast path.
                        ctrl.Connection().WriteInput(winrt::array_view<const char16_t>{ reinterpret_cast<const char16_t*>(input.data()), static_cast<uint32_t>(input.size()) });
                        ++sent;
                        continue;
                    }
                }
                catch (...) {}
                ++skipped;
            }
            if (skipped)
                _ShowControlNoticeDialog(L"AI 일괄 전송", hstring{ std::to_wstring(sent) + L"개 전송 · 상태가 변경되거나 연결이 끊긴 " + std::to_wstring(skipped) + L"개 건너뜀" });
        }
        catch (...) { _ShowControlNoticeDialog(L"AI 일괄 전송", L"대상 세션 또는 입력 창을 열 수 없습니다."); }
    }
