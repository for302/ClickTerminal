// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "ProjectSidebar.h"
#include "ProjectSidebar.g.cpp"
#include "ContextMeter.h"
#include "AddProjectDialog.h"
#include "ProjectOrganizerDialog.h"
#include "AISetupPage.h"
#include "SettingsDialog.h"
#include "CTuxSettings.h"
#include <json/json.h>
#include <sstream>
#include <ShlObj.h>
#include <fstream>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.System.Threading.h>

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Media;

namespace
{
    using State = ClickTerminal::AgentState;
    using View = ClickTerminal::SessionView;
    const wchar_t* StateLabel(State s)
    {
        switch (s)
        {
        case State::Working: return L"● 실행 중";
        case State::Waiting: return L"? 응답 필요";
        case State::Done: return L"✓ 완료";
        case State::Error: return L"! 오류";
        case State::Shell: return L"○ 터미널";
        default: return L"◇ 미확인";
        }
    }

    bool ContextWarning(const View& s)
    {
        return s.aiRunning && s.total && uint64_t{ s.used } * 5 >= uint64_t{ s.total } * 4;
    }

    std::wstring PaneLabel(const View& s, size_t index)
    {
        auto text = std::to_wstring(index + 1) + L" · " + (s.tool.empty() ? s.shell : s.tool);
        if (!s.sessionName.empty()) text += L" · " + s.sessionName;
        if (!s.nickname.empty()) text += L" · " + s.nickname;
        text += L"  ";
        text += StateLabel(s.state);
        if (s.total) text += L"  " + std::to_wstring(100ull * s.used / s.total) + L"%";
        if (ContextWarning(s)) text += L" · 컨텍스트 80% 이상";
        return text;
    }

    size_t WaitingCount(const std::vector<View>& items)
    {
        return static_cast<size_t>(std::count_if(items.begin(), items.end(), [](const auto& s) { return s.state == State::Waiting; }));
    }

    static void DbgLog(const wchar_t* msg)
    {
        wchar_t raw[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, raw)))
        {
            std::wstring p = std::wstring(raw) + L"\\ClickTerminal\\ctux-debug.log";
            std::wofstream f(p, std::ios::app);
            f << msg << L"\n";
        }
    }

    // Recursively search the visual tree for a named element.
    static DependencyObject FindDescendantByName(DependencyObject const& root, hstring const& name)
    {
        int count = VisualTreeHelper::GetChildrenCount(root);
        for (int i = 0; i < count; ++i)
        {
            auto child = VisualTreeHelper::GetChild(root, i);
            if (auto fe = child.try_as<FrameworkElement>())
                if (fe.Name() == name) return child;
            if (auto found = FindDescendantByName(child, name))
                return found;
        }
        return nullptr;
    }

    static void ApplyDarkSmoke(ContentDialog const& dlg)
    {
        auto xamlRoot = dlg.XamlRoot();
        dlg.Opened([xamlRoot](ContentDialog const& sender, ContentDialogOpenedEventArgs const&)
        {
            DbgLog(L"[Smoke] Opened fired");

            DependencyObject node{ nullptr };

            // Approach 1: walk visual tree from the ContentDialog itself
            int topChildren = VisualTreeHelper::GetChildrenCount(sender);
            std::wstring childMsg = L"[Smoke] sender child count: " + std::to_wstring(topChildren);
            DbgLog(childMsg.c_str());

            node = FindDescendantByName(sender, L"SmokeLayerBackground");
            DbgLog(node ? L"[Smoke] Found via sender" : L"[Smoke] Not found via sender");

            // Approach 2: walk all open popups in the XamlRoot
            if (!node && xamlRoot)
            {
                try
                {
                    auto popups = VisualTreeHelper::GetOpenPopupsForXamlRoot(xamlRoot);
                    std::wstring popMsg = L"[Smoke] open popup count: " + std::to_wstring(popups.Size());
                    DbgLog(popMsg.c_str());
                    for (auto const& popup : popups)
                    {
                        node = FindDescendantByName(popup.as<DependencyObject>(), L"SmokeLayerBackground");
                        if (node) { DbgLog(L"[Smoke] Found in popup"); break; }
                    }
                    if (!node) DbgLog(L"[Smoke] Not found in any popup");
                }
                catch (...) { DbgLog(L"[Smoke] GetOpenPopupsForXamlRoot threw"); }
            }

            if (auto shape = node.try_as<winrt::Windows::UI::Xaml::Shapes::Shape>())
            {
                DbgLog(L"[Smoke] Applying dark fill");
                winrt::Windows::UI::Color c{ 0x99, 0, 0, 0 };
                shape.Fill(winrt::Windows::UI::Xaml::Media::SolidColorBrush{ c });
            }
            else
            {
                DbgLog(L"[Smoke] node null or not a Shape");
            }
        });
    }

    static winrt::Windows::UI::Color ParseHexColor(const std::wstring& hex)
    {
        std::wstring h = hex;
        if (!h.empty() && h[0] == L'#') h = h.substr(1);
        uint32_t v = 0;
        for (auto c : h) {
            v <<= 4;
            if (c >= L'0' && c <= L'9') v |= c - L'0';
            else if (c >= L'a' && c <= L'f') v |= c - L'a' + 10;
            else if (c >= L'A' && c <= L'F') v |= c - L'A' + 10;
        }
        if (h.size() == 6) return { 0xFF, uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v) };
        if (h.size() == 8) return { uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v) };
        return { 0xFF, 0x40, 0x40, 0x40 };
    }

    static SolidColorBrush MakeBrush(const std::wstring& hex)
    {
        return SolidColorBrush{ ParseHexColor(hex) };
    }

    static std::wstring JsonNarrowToWide(const std::string& s)
    {
        if (s.empty()) return {};
        const int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        std::wstring result(static_cast<size_t>(len) - 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, result.data(), len);
        return result;
    }

    static std::string JsonWideToNarrow(const std::wstring& ws)
    {
        if (ws.empty()) return {};
        const int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string result(static_cast<size_t>(len) - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, result.data(), len, nullptr, nullptr);
        return result;
    }

    // Lighten (dark theme) or darken (light theme) a hex color for card backgrounds
    static winrt::Windows::UI::Color CardColor(const std::wstring& hex, bool isLight)
    {
        auto c = ParseHexColor(hex);
        int shift = isLight ? -25 : 18;
        c.R = static_cast<uint8_t>(std::clamp((int)c.R + shift, 0, 255));
        c.G = static_cast<uint8_t>(std::clamp((int)c.G + shift, 0, 255));
        c.B = static_cast<uint8_t>(std::clamp((int)c.B + shift, 0, 255));
        return c;
    }
}

namespace winrt::TerminalApp::implementation
{
    ProjectSidebar::ProjectSidebar()
    {
        DbgLog(L"[Sidebar] ctor start");
        InitializeComponent();
        DbgLog(L"[Sidebar] InitializeComponent OK");

        auto settings = ClickTerminal::CTuxSettings::Load();
        DbgLog(L"[Sidebar] CTuxSettings loaded");
        _activeTheme        = settings.GetActiveTheme();
        DbgLog(L"[Sidebar] GetActiveTheme OK");

        _projectManager = std::make_unique<ClickTerminal::ProjectManager>(settings.ProjectsConfigPath);
        _projectManager->LoadProjects();
        DbgLog(L"[Sidebar] projects loaded");

        _layoutManager = std::make_unique<ClickTerminal::LayoutManager>();
        _layoutManager->LoadLayouts();

        _compact = settings.CompactSidebar;
        _filter = settings.SidebarFilter;
        _layoutsCollapsed = settings.LayoutsCollapsed;
        auto weak = get_weak();
        auto wire = [weak](const Button& button, int filter) {
            button.Click([weak, filter](auto&&, auto&&) {
                if (auto self = weak.get())
                {
                    self->_filter = filter;
                    self->_SaveView();
                    self->_CloseSearch();
                }
            });
        };
        MenuFlyout folders;
        for (const bool collapse : { false, true })
        {
            MenuFlyoutItem action;
            action.Text(collapse ? L"모든 그룹 접기" : L"모든 그룹 펼치기");
            action.Click([weak, collapse](auto&&, auto&&) {
                if (const auto self = weak.get())
                {
                    self->_filter = 0;
                    for (const auto& folder : self->_projectManager->GetFolders())
                        self->_projectManager->SetFolderCollapsed(folder.Id, collapse);
                    self->_projectManager->SaveProjects();
                    self->_SaveView();
                    self->_CloseSearch();
                }
            });
            folders.Items().Append(action);
        }
        ProjectsLabel().ContextFlyout(folders);
        AddLayoutButton().Click([weak](const IInspectable&, const RoutedEventArgs&) {
            if (auto self = weak.get()) self->AddLayoutRequested.raise(*self, hstring{});
        });
        SizeChanged([weak](const IInspectable&, const SizeChangedEventArgs& args) {
            if (auto self = weak.get())
            {
                const double available = std::max(0.0, static_cast<double>(args.NewSize().Height) - 195.0);
                self->LayoutScroller().MaxHeight(available * 0.45);
                self->PinScroller().MaxHeight(available * 0.32);
            }
        });
        ToolTipService::SetToolTip(ProjectsLabel(), box_value(L"우클릭으로 모든 그룹 펼치기 또는 접기"));
        wire(FilterAll(), 0);
        wire(FilterOpen(), 1);
        wire(FilterWaiting(), 2);
        DensityButton().Click([weak](auto&&, auto&&) {
            if (auto self = weak.get())
            {
                self->_compact = !self->_compact;
                self->_SaveView();
                self->_CloseSearch();
            }
        });
        FindButton().Click([weak](auto&&, auto&&) {
            if (auto self = weak.get())
            {
                if (self->SearchBox().Visibility() == Visibility::Visible) self->_CloseSearch();
                else self->ShowSearch();
            }
        });
        SearchBox().TextChanged([weak](auto&&, auto&&) {
            if (auto self = weak.get(); self && self->SearchBox().Visibility() == Visibility::Visible)
                self->_SearchResults();
        });
        SearchBox().KeyDown([weak](auto&&, const Windows::UI::Xaml::Input::KeyRoutedEventArgs& e) {
            const auto self = weak.get();
            if (!self) return;
            const auto key = e.OriginalKey();
            if (key == Windows::System::VirtualKey::Escape || key == Windows::System::VirtualKey::Enter)
            {
                e.Handled(true);
                if (key == Windows::System::VirtualKey::Escape) self->_CloseSearch();
                else self->_OpenResult(0);
                return;
            }
            // XAML Islands routes WM_CHAR to the terminal. Leave TSF and shortcuts alone.
            const auto vk = static_cast<UINT>(key);
            if (vk == VK_PROCESSKEY || (::GetKeyState(VK_CONTROL) & 0x8000) || (::GetKeyState(VK_MENU) & 0x8000)) return;
            BYTE keys[256]{};
            WCHAR chars[4]{};
            if (::GetKeyboardState(keys) && ::ToUnicode(vk, ::MapVirtualKey(vk, MAPVK_VK_TO_VSC), keys, chars, 4, 0) == 1 && chars[0] >= L' ')
            {
                self->SearchBox().SelectedText(hstring{ chars });
                e.Handled(true);
            }
        });
        _ApplyTheme(_activeTheme);
        DbgLog(L"[Sidebar] BuildProjectList OK");
    }

    void ProjectSidebar::_ApplyTheme(const ClickTerminal::CTuxTheme& theme)
    {
        // Set WinUI theme FIRST so ThemeResource re-evaluation happens
        // before we set local brush values (prevents ThemeResource override)
        auto elemTheme = theme.IsLightMode ? ElementTheme::Light : ElementTheme::Dark;
        RequestedTheme(elemTheme);
        _activeTheme = theme;

        auto& c = theme.Colors;
        try
        {
            SidebarHeaderPanel().Background(MakeBrush(c.SidebarHeaderBg));
            LayoutScroller().Background(MakeBrush(c.SidebarBg));
            PinScroller().Background(MakeBrush(c.SidebarBg));
            SidebarBodyPanel().Background(MakeBrush(c.SidebarBg));
            ViewPanel().Background(MakeBrush(c.SidebarBg));
            SidebarFooterPanel().Background(MakeBrush(c.SidebarHeaderBg));
            ProjectsLabel().Foreground(MakeBrush(c.SidebarTextMuted));
        }
        catch (...) {}

        _BuildProjectList();
    }

    void ProjectSidebar::Refresh()
    {
        _projectManager->ReloadProjects();
        _BuildProjectList();
    }

    void ProjectSidebar::RefreshTheme()
    {
        auto settings       = ClickTerminal::CTuxSettings::Load();
        _activeTheme        = settings.GetActiveTheme();
        _ApplyTheme(_activeTheme);
    }

    void ProjectSidebar::ShowEditProject(const winrt::hstring& projectId)
    {
        _ShowEditDialog(std::wstring{ projectId });
    }

    void ProjectSidebar::SetSessionActive(const winrt::hstring& projectId, bool active)
    {
        if (_hasSnapshot) return;
        auto id = std::wstring{ projectId };
        _activeSessions[id] = active;
        if (!active)
        {
            _contextUsage.erase(id);
            _meterControls.erase(id);
        }
        _BuildProjectList();
    }

    void ProjectSidebar::UpdateContextUsage(const winrt::hstring& projectId, uint32_t usedTokens, uint32_t totalTokens)
    {
        if (_hasSnapshot) return;
        auto id = std::wstring{ projectId };
        _contextUsage[id] = { usedTokens, totalTokens };

        // Update existing meter control without rebuilding the whole list
        auto it = _meterControls.find(id);
        if (it != _meterControls.end())
        {
            auto meterImpl = winrt::get_self<implementation::ContextMeter>(it->second);
            if (meterImpl)
            {
                meterImpl->SetUsage(usedTokens, totalTokens);
            }
        }
    }

    void ProjectSidebar::RefreshLayouts()
    {
        _layoutManager->LoadLayouts();
        _BuildProjectList();
    }

    void ProjectSidebar::_SaveView()
    {
        auto settings = ClickTerminal::CTuxSettings::Load();
        settings.CompactSidebar = _compact;
        settings.SidebarFilter = _filter;
        settings.LayoutsCollapsed = _layoutsCollapsed;
        settings.Save();
    }

    void ProjectSidebar::UpdateSessions(const std::vector<ClickTerminal::SessionView>& sessions)
    {
        _hasSnapshot = true;
        auto old = std::move(_sessions);
        _sessions.clear();
        const auto previousFocus = _activeTerminalProjectId;
        _activeTerminalProjectId.clear();
        for (const auto& item : sessions)
        {
            _sessions[item.projectId].push_back(item);
            if (item.focused)
            {
                _activeTerminalProjectId = item.projectId;
                _recent[item.projectId] = item.id;
            }
        }
        _Highlight(previousFocus);
        _Highlight(_activeTerminalProjectId);
        auto previous = std::move(_activeSessions);
        _activeSessions.clear();
        _contextUsage.clear();
        bool rebuild = false;
        for (const auto& [id, items] : _sessions)
        {
            const auto& before = old[id];
            for (const auto& item : items)
            {
                const auto prev = std::find_if(before.begin(), before.end(), [&](const auto& b) { return b.id == item.id; });
                if (prev == before.end()) _collapsed[id] = false;
                if (prev == before.end() || prev->aiRunning != item.aiRunning ||
                    (_filter == 2 && prev->state != item.state)) rebuild = true;
            }
            if (before.size() != items.size() || (_filter == 1 && before.empty()) ||
                (_filter == 2 && !WaitingCount(before) != !WaitingCount(items))) rebuild = true;
            old.erase(id);
            const auto running = std::find_if(items.begin(), items.end(), [](const auto& s) { return s.aiRunning; });
            if (running != items.end())
            {
                _activeSessions[id] = true;
                auto& usage = _contextUsage[id];
                for (const auto& item : items)
                {
                    if (item.aiRunning && item.total &&
                        (!usage.second || uint64_t{ item.used } * usage.second > uint64_t{ usage.first } * item.total))
                        usage = { item.used, item.total };
                }
            }
        }
        if (!old.empty()) rebuild = true;
        if (previous != _activeSessions) rebuild = true;
        if (rebuild || SearchBox().Visibility() == Visibility::Visible) _BuildProjectList();
        else _RefreshBadges();
    }

    void ProjectSidebar::_RefreshBadges()
    {
        for (const auto& [id, items] : _sessions)
        {
            for (size_t i = 0; i < items.size(); ++i)
            {
                const auto& item = items[i];
                if (!_rows.count(item.id)) continue;
                auto row = _rows.at(item.id);
                const auto& labels = _labels.at(item.id);
                row.BorderThickness({ 2, 0, 0, 0 });
                row.BorderBrush(MakeBrush(item.focused ? _activeTheme.Colors.SidebarText : _activeTheme.Colors.SidebarBg));
                row.Background(MakeBrush(item.focused ? _activeTheme.Colors.SidebarHeaderBg : _activeTheme.Colors.SidebarBg));
                const auto light = _activeTheme.IsLightMode;
                auto color = _activeTheme.Colors.SidebarText;
                if (item.state == State::Working) color = light ? L"#1458A0" : L"#83C5FF";
                if (item.state == State::Waiting) color = light ? L"#954400" : L"#FFC16A";
                if (item.state == State::Done) color = light ? L"#10613A" : L"#74D89D";
                if (item.state == State::Error) color = light ? L"#B82020" : L"#FF8E8E";
                auto tool = item.aiRunning ? item.tool : item.shell;
                auto iconColor = _activeTheme.Colors.SidebarText;
                const wchar_t* icon = L">_";
                if (tool == L"claude")
                {
                    tool = L"Claude Code";
                    icon = L"✳";
                    iconColor = light ? L"#A6471A" : L"#F6A478";
                }
                else if (tool == L"codex")
                {
                    tool = L"Codex";
                    icon = L"‹›";
                    iconColor = light ? L"#096A62" : L"#73D8C3";
                }
                else if (tool == L"gemini")
                {
                    tool = L"Gemini";
                    icon = L"✦";
                    iconColor = light ? L"#4643AC" : L"#ACACFF";
                }
                labels.icon.Text(icon);
                labels.icon.Foreground(MakeBrush(iconColor));
                const bool warn = ContextWarning(item);
                const bool detailed = !_compact && item.aiRunning;
                auto name = item.nickname.empty() ? item.sessionName : item.nickname;
                if (name.empty())
                    name = tool + (items.size() > 1 ? L"  #" + std::to_wstring(i + 1) : L"");
                if (!detailed)
                    name = (warn ? L"⚠ " : L"") + std::wstring(1, StateLabel(item.state)[0]) + L"  " + name;
                labels.name.Text(hstring{ name });
                labels.name.Foreground(MakeBrush(detailed ? _activeTheme.Colors.SidebarText : color));
                labels.status.Visibility(detailed ? Visibility::Visible : Visibility::Collapsed);
                if (detailed)
                {
                    labels.status.Foreground(MakeBrush(color));
                    labels.status.Text(hstring{ std::wstring{ StateLabel(item.state) } +
                        (warn ? L"  ·  ⚠ 80% 이상" : L"") });
                }
                auto tip = PaneLabel(item, i);
                if (auto ring = _rings.find(item.id); ring != _rings.end())
                {
                    winrt::get_self<implementation::ContextMeter>(ring->second)->SetUsage(item.used, item.total);
                    tip += item.total ? L"\n" + std::to_wstring(item.used) + L" / " + std::to_wstring(item.total) + L" 토큰" :
                        std::wstring{ L"\n사용량 대기 중 · CLI 훅 또는 Claude 상태줄 연결을 확인하세요." };
                }
                winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetName(row, hstring{ tip });
                ToolTipService::SetToolTip(row, box_value(hstring{ tip + L"\n우클릭으로 터미널 관리" }));
            }
        }
        size_t totalWaiting = 0;
        for (const auto& [id, items] : _sessions) totalWaiting += WaitingCount(items);
        FilterWaiting().Content(box_value(hstring{ totalWaiting ? L"응답 필요 " + std::to_wstring(totalWaiting) : L"응답 필요" }));
        std::unordered_map<std::wstring, std::pair<size_t, size_t>> groups;
        for (const auto& p : _projectManager->GetAllProjects())
        {
            const auto it = _sessions.find(p.Id);
            const auto badge = _badges.find(p.Id);
            if (it == _sessions.end())
            {
                if (badge != _badges.end()) badge->second.Visibility(Visibility::Collapsed);
                continue;
            }
            const auto& items = it->second;
            const auto waiting = WaitingCount(items);
            if (!p.Pinned)
            {
                auto& count = groups[p.FolderId];
                count.first += items.size();
                count.second += waiting;
            }
            if (badge == _badges.end()) continue;
            auto state = items.front().state;
            for (const auto preferred : { State::Working, State::Error, State::Waiting })
                if (std::any_of(items.begin(), items.end(), [preferred](const auto& s) { return s.state == preferred; })) state = preferred;
            const auto light = _activeTheme.IsLightMode;
            auto color = _activeTheme.Colors.SidebarTextMuted;
            if (state == State::Done) color = light ? L"#10613A" : L"#74D89D";
            if (state == State::Working) color = light ? L"#1458A0" : L"#83C5FF";
            if (state == State::Waiting) color = light ? L"#954400" : L"#FFC16A";
            if (state == State::Error) color = light ? L"#B82020" : L"#FF8E8E";
            const auto& label = badge->second;
            label.Visibility(Visibility::Visible);
            // Keep the title readable even with a meter, a pin and multiple open panes.
            std::wstring marker(1, StateLabel(state)[0]);
            if (items.size() > 1 || _collapsed[p.Id]) marker += L" " + std::to_wstring(items.size());
            label.Text(hstring{ marker });
            label.Foreground(MakeBrush(color));
            std::wstring tip;
            for (size_t i = 0; i < items.size(); ++i) tip += (i ? L"\n" : L"") + PaneLabel(items[i], i);
            ToolTipService::SetToolTip(label, box_value(hstring{ tip }));
            if (auto meter = _meterControls.find(p.Id); meter != _meterControls.end() && _contextUsage.count(p.Id))
            {
                const auto [used, total] = _contextUsage.at(p.Id);
                winrt::get_self<implementation::ContextMeter>(meter->second)->SetUsage(used, total);
                auto title = total ? L"컨텍스트 · 최고 사용률 (" + std::to_wstring(used) + L" / " +
                                     std::to_wstring(total) + L" 토큰)" : std::wstring{ L"컨텍스트 정보 대기 중" };
                ToolTipService::SetToolTip(meter->second, box_value(hstring{ title + L"\n" + tip }));
            }
        }
        for (const auto& folder : _projectManager->GetFolders())
        {
            if (auto it = _folderLabels.find(folder.Id); it != _folderLabels.end())
            {
                const auto [open, waiting] = groups[folder.Id];
                auto title = folder.Name;
                if (open) title += L"  · " + std::to_wstring(open);
                if (waiting) title += L"  ? " + std::to_wstring(waiting);
                it->second.Text(hstring{ title });
            }
        }
    }

    void ProjectSidebar::_Choose(const std::wstring& id)
    {
        const auto found = _sessions.find(id);
        if (found == _sessions.end())
        {
            OpenTerminalRequested.raise(*this, hstring{ id });
            return;
        }
        const auto& items = found->second;
        std::wstring key;
        for (const auto& s : items)
        {
            if (_filter == 2 && s.state != State::Waiting) continue;
            if (key.empty() || s.id == _recent[id]) key = s.id;
        }
        if (FocusSession && !key.empty()) FocusSession(key);
    }

    void ProjectSidebar::_AppendSessions(const std::wstring& id, const StackPanel& panel)
    {
        if (!_sessions.count(id) || (_collapsed[id] && _filter != 2)) return;
        for (const auto& s : _sessions.at(id))
        {
            if (_filter == 2 && s.state != State::Waiting) continue;
            Button row;
            row.HorizontalAlignment(HorizontalAlignment::Stretch);
            row.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            row.Padding({ 9, 1, 4, 1 });
            row.Margin({ 12, 0, 0, 0 });
            Grid content;
            SessionLabels labels;
            labels.icon.FontFamily(Media::FontFamily{ L"Segoe UI Symbol" });
            labels.icon.FontSize(14);
            labels.icon.Width(19);
            labels.icon.TextAlignment(winrt::Windows::UI::Xaml::TextAlignment::Center);
            labels.icon.HorizontalAlignment(HorizontalAlignment::Left);
            labels.icon.VerticalAlignment(VerticalAlignment::Center);
            content.Children().Append(labels.icon);
            StackPanel text;
            text.VerticalAlignment(VerticalAlignment::Center);
            text.Margin({ 23, 1, s.aiRunning ? 36.0 : 0.0, 1 });
            labels.name.FontSize(12);
            labels.status.FontSize(10);
            labels.name.TextTrimming(TextTrimming::CharacterEllipsis);
            labels.status.TextTrimming(TextTrimming::CharacterEllipsis);
            text.Children().Append(labels.name);
            text.Children().Append(labels.status);
            content.Children().Append(text);
            if (s.aiRunning)
            {
                winrt::TerminalApp::ContextMeter meter;
                meter.HorizontalAlignment(HorizontalAlignment::Right);
                content.Children().Append(meter);
                _rings.emplace(s.id, meter);
            }
            row.Content(content);
            row.Click([key = s.id, weak = get_weak()](auto&&, auto&&) {
                if (auto self = weak.get(); self && self->FocusSession) self->FocusSession(key);
            });
            MenuFlyout actions;
            MenuFlyoutItem rename;
            rename.Text(L"터미널 별명 변경");
            rename.Click([key = s.id, weak = get_weak()](auto&&, auto&&) {
                if (auto self = weak.get()) self->_RenameSession(key);
            });
            actions.Items().Append(rename);
            MenuFlyoutItem move;
            move.Text(L"새 탭으로 이동");
            move.Click([key = s.id, weak = get_weak()](auto&&, auto&&) {
                if (auto self = weak.get(); self && self->MoveSessionToNewTab) self->MoveSessionToNewTab(key);
            });
            actions.Items().Append(move);
            actions.Items().Append(MenuFlyoutSeparator{});
            MenuFlyoutItem close;
            close.Text(L"터미널 닫기…");
            close.Click([key = s.id, weak = get_weak()](auto&&, auto&&) {
                if (auto self = weak.get(); self && self->CloseSession) self->CloseSession(key);
            });
            actions.Items().Append(close);
            row.ContextFlyout(actions);
            _labels.emplace(s.id, labels);
            _rows.emplace(s.id, row);
            panel.Children().Append(row);
        }
    }

    safe_void_coroutine ProjectSidebar::_RenameSession(std::wstring key)
    {
        auto weak = get_weak();
        TextBox input;
        input.Header(box_value(L"비워 두면 원래 이름을 표시합니다."));
        input.MaxLength(80);
        // Read the current nickname at invocation, not when the menu was built.
        for (const auto& group : _sessions)
            for (const auto& session : group.second)
                if (session.id == key)
                {
                    input.Text(hstring{ session.nickname });
                    input.PlaceholderText(hstring{ session.sessionName });
                }
        ContentDialog dialog;
        dialog.Title(box_value(L"터미널 별명 변경"));
        dialog.Content(input);
        dialog.PrimaryButtonText(L"저장");
        dialog.CloseButtonText(L"취소");
        dialog.DefaultButton(ContentDialogButton::Primary);
        dialog.XamlRoot(XamlRoot());
        dialog.RequestedTheme(_activeTheme.IsLightMode ? ElementTheme::Light : ElementTheme::Dark);
        try
        {
            const auto result = co_await dialog.ShowAsync();
            if (result != ContentDialogResult::Primary) co_return;
        }
        catch (const winrt::hresult_error&) { co_return; }
        if (auto self = weak.get(); self && self->RenameSession)
        {
            std::wstring name{ input.Text() };
            const auto first = name.find_first_not_of(L" \t\r\n");
            if (first == std::wstring::npos) name.clear();
            else name = name.substr(first, name.find_last_not_of(L" \t\r\n") - first + 1);
            self->RenameSession(key, name);
        }
    }

    void ProjectSidebar::ShowSearch()
    {
        SearchBox().Visibility(Visibility::Visible);
        _BuildProjectList();
        SearchBox().Focus(FocusState::Programmatic);
        SearchBox().SelectAll();
    }

    void ProjectSidebar::_CloseSearch()
    {
        SearchBox().Visibility(Visibility::Collapsed);
        SearchBox().Text(L"");
        _results.clear();
        _BuildProjectList();
    }

    void ProjectSidebar::_OpenResult(size_t index)
    {
        if (index >= _results.size()) return;
        const auto [project, key] = _results[index];
        _CloseSearch();
        if (key.empty()) OpenTerminalRequested.raise(*this, hstring{ project });
        else if (FocusSession) FocusSession(key);
    }

    void ProjectSidebar::_SearchResults()
    {
        auto panel = ProjectListPanel().Children();
        panel.Clear();
        _results.clear();
        const std::wstring query{ SearchBox().Text() };
        const auto projects = _projectManager->GetAllProjects();
        std::unordered_map<std::wstring, std::wstring> groupNames;
        for (const auto& folder : _projectManager->GetFolders())
            groupNames.emplace(folder.Id, folder.Name);
        auto add = [&](const std::wstring& title, const std::wstring& project, const std::wstring& key) {
            if (!query.empty() && ::FindStringOrdinal(FIND_FROMSTART, title.c_str(), -1, query.c_str(), -1, TRUE) < 0) return;
            Button row;
            row.HorizontalAlignment(HorizontalAlignment::Stretch);
            row.HorizontalContentAlignment(HorizontalAlignment::Left);
            TextBlock caption;
            caption.Text(hstring{ title });
            caption.TextWrapping(TextWrapping::Wrap);
            caption.FontSize(12);
            row.Content(caption);
            row.Click([weak = get_weak(), index = _results.size()](auto&&, auto&&) {
                if (auto self = weak.get()) self->_OpenResult(index);
            });
            panel.Append(row);
            _results.emplace_back(project, key);
        };
        for (bool waiting : { true, false })
        {
            if (const auto other = _sessions.find(L""); other != _sessions.end())
                for (size_t i = 0; i < other->second.size(); ++i)
                {
                    const auto& item = other->second[i];
                    if ((item.state == State::Waiting) == waiting)
                        add(L"기타 터미널 · " + PaneLabel(item, i), L"", item.id);
                }
            for (const auto& p : projects)
            {
                const auto group = groupNames.find(p.FolderId);
                const auto title = group == groupNames.end() ? p.Name : group->second + L" / " + p.Name;
                if (const auto it = _sessions.find(p.Id); it != _sessions.end())
                {
                    for (size_t i = 0; i < it->second.size(); ++i)
                    {
                        const auto& item = it->second[i];
                        if ((item.state == State::Waiting) == waiting)
                            add(title + L" · " + PaneLabel(item, i), p.Id, item.id);
                    }
                }
                else if (!waiting) add(title, p.Id, L"");
            }
        }
        if (_results.empty())
        {
            TextBlock empty;
            empty.Text(L"검색 결과가 없습니다.");
            panel.Append(empty);
        }
    }

    void ProjectSidebar::_BuildProjectList()
    {
        _rows.clear();
        _labels.clear();
        _rings.clear();
        _badges.clear();
        _folderLabels.clear();
        _cards.clear();
        _meterControls.clear();
        ProjectListPanel().Children().Clear();
        PinnedListPanel().Children().Clear();
        LayoutListPanel().Children().Clear();
        _BuildLayoutSection();
        FilterAll().Opacity(_filter == 0 ? 1 : 0.65);
        FilterOpen().Opacity(_filter == 1 ? 1 : 0.65);
        FilterWaiting().Opacity(_filter == 2 ? 1 : 0.65);
        ToolTipService::SetToolTip(DensityButton(), box_value(_compact ? hstring{ L"상세 보기" } : hstring{ L"간단 보기" }));
        if (SearchBox().Visibility() == Visibility::Visible)
        {
            _SearchResults();
            return;
        }


        auto projects = _projectManager->GetAllProjects(); // Order asc
        auto folders  = _projectManager->GetFolders();     // Order asc
        if (_filter)
        {
            std::erase_if(projects, [&](const auto& project) {
                const auto it = _sessions.find(project.Id);
                return it == _sessions.end() || (_filter == 2 && !WaitingCount(it->second));
            });
            std::erase_if(folders, [&](const auto& folder) {
                return std::none_of(projects.begin(), projects.end(), [&](const auto& p) { return p.FolderId == folder.Id; });
            });
        }

        const bool others = _sessions.count(L"") && (_filter != 2 || WaitingCount(_sessions.at(L"")));
        if (!others && projects.empty() && folders.empty())
        {
            TextBlock emptyText;
            emptyText.Text(_filter == 2 ? L"응답이 필요한 페인이 없습니다." : _filter ? L"열린 프로젝트가 없습니다." : L"프로젝트가 없습니다.\n+ 버튼으로 추가하세요.");
            _RefreshBadges();
            emptyText.FontSize(12.0);
            emptyText.Opacity(0.5);
            emptyText.TextWrapping(TextWrapping::Wrap);
            emptyText.Margin({ 8, 16, 8, 0 });
            emptyText.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
            ProjectListPanel().Children().Append(emptyText);
            return;
        }

        for (const auto& project : projects)
            if (project.Pinned) PinnedListPanel().Children().Append(_BuildProjectCard(project));
        std::erase_if(folders, [&](const auto& folder) {
            return std::any_of(projects.begin(), projects.end(), [&](const auto& p) { return p.Pinned && p.FolderId == folder.Id; }) &&
                   std::none_of(projects.begin(), projects.end(), [&](const auto& p) { return !p.Pinned && p.FolderId == folder.Id; });
        });
        std::erase_if(projects, [](const auto& p) { return p.Pinned; });

        auto isKnownFolder = [&folders](const std::wstring& fid) {
            return std::any_of(folders.begin(), folders.end(),
                               [&fid](const ClickTerminal::ProjectFolder& f) { return f.Id == fid; });
        };

        // Folder groups first (Order asc), each with its member projects
        for (const auto& folder : folders)
        {
            const auto folderId  = folder.Id;
            const bool collapsed = !_filter && folder.Collapsed;

            // Header row: [▶/▼ chevron] [folder name] — click toggles collapse
            Border header;
            header.Padding({ 6, 5, 6, 5 });
            header.Margin({ 0, 4, 0, 2 });
            header.CornerRadius({ 4, 4, 4, 4 });
            header.Background(SolidColorBrush{ winrt::Windows::UI::Color{ 0, 0, 0, 0 } }); // transparent, hit-testable

            StackPanel headerPanel;
            headerPanel.Orientation(Orientation::Horizontal);
            headerPanel.Spacing(6.0);

            FontIcon chevron;
            chevron.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily{ L"Segoe MDL2 Assets" });
            chevron.Glyph(collapsed ? L"\xE76C" : L"\xE70D"); // ▶ / ▼
            chevron.FontSize(9.0);
            chevron.VerticalAlignment(VerticalAlignment::Center);
            chevron.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
            headerPanel.Children().Append(chevron);

            FontIcon folderIcon;
            folderIcon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily{ L"Segoe MDL2 Assets" });
            folderIcon.Glyph(L"\xE8B7"); // folder
            folderIcon.FontSize(11.0);
            folderIcon.VerticalAlignment(VerticalAlignment::Center);
            folderIcon.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
            headerPanel.Children().Append(folderIcon);

            TextBlock folderName;
            _folderLabels.emplace(folder.Id, folderName);
            folderName.Text(hstring{ folder.Name });
            folderName.FontSize(11.0);
            folderName.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
            folderName.VerticalAlignment(VerticalAlignment::Center);
            folderName.TextTrimming(TextTrimming::CharacterEllipsis);
            folderName.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
            headerPanel.Children().Append(folderName);

            header.Child(headerPanel);
            header.IsHitTestVisible(!_filter);
            header.Tapped([folderId, collapsed, weakSelf = get_weak()](
                              const IInspectable&,
                              const winrt::Windows::UI::Xaml::Input::TappedRoutedEventArgs&) {
                if (auto self = weakSelf.get())
                {
                    if (self->_filter) return;
                    self->_projectManager->SetFolderCollapsed(folderId, !collapsed);
                    self->_projectManager->SaveProjects();
                    self->_BuildProjectList();
                }
            });
            ProjectListPanel().Children().Append(header);

            if (!collapsed)
            {
                for (const auto& project : projects)
                {
                    if (project.FolderId != folderId) continue;
                    auto card = _BuildProjectCard(project);
                    if (auto fe = card.try_as<FrameworkElement>())
                        fe.Margin({ 8, 0, 0, 2 }); // indent under the folder
                    ProjectListPanel().Children().Append(card);
                }
            }
        }

        // Root projects (no folder, or orphaned folder id)
        for (const auto& project : projects)
        {
            if (!project.FolderId.empty() && isKnownFolder(project.FolderId)) continue;
            ProjectListPanel().Children().Append(_BuildProjectCard(project));
        }
        if (others)
        {
            TextBlock title;
            title.Text(L"기타 터미널");
            title.Margin({ 6, 8, 0, 3 });
            title.FontSize(11);
            title.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
            ProjectListPanel().Children().Append(title);
            _AppendSessions(L"", ProjectListPanel());
        }
        _RefreshBadges();
    }

    static GridLength MakeStar()
    {
        GridLength gl;
        gl.Value = 1.0;
        gl.GridUnitType = GridUnitType::Star;
        return gl;
    }

    static GridLength MakeAuto()
    {
        GridLength gl;
        gl.Value = 1.0;
        gl.GridUnitType = GridUnitType::Auto;
        return gl;
    }

    void ProjectSidebar::_BuildLayoutSection()
    {
        auto layouts = _layoutManager->GetAllLayouts();

        // Header row: [LAYOUTS ......... ⚙(reorder)]
        // Always shown so layouts can be added even when none exist yet.
        Grid headerRow;
        {
            ColumnDefinition hc0; hc0.Width(MakeStar());
            ColumnDefinition hc1; hc1.Width(MakeAuto());
            headerRow.ColumnDefinitions().Append(hc0);
            headerRow.ColumnDefinitions().Append(hc1);
            headerRow.Margin({ 2, 2, 2, 4 });

            TextBlock sectionLabel;
            sectionLabel.Text(_layoutsCollapsed ? L"▶  LAYOUTS" : L"▼  LAYOUTS");
            sectionLabel.Tapped([weak = get_weak()](auto&&, auto&&) {
                if (auto self = weak.get())
                {
                    self->_layoutsCollapsed = !self->_layoutsCollapsed;
                    self->_SaveView();
                    self->_BuildProjectList();
                }
            });
            sectionLabel.FontSize(11.0);
            sectionLabel.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
            sectionLabel.VerticalAlignment(VerticalAlignment::Center);
            sectionLabel.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
            Grid::SetColumn(sectionLabel, 0);
            headerRow.Children().Append(sectionLabel);

            auto makeHeaderBtn = [&](const wchar_t* glyph, const wchar_t* tooltip) {
                Button btn;
                btn.Width(22.0);
                btn.Height(22.0);
                btn.Padding({ 0, 0, 0, 0 });
                btn.BorderThickness({ 0, 0, 0, 0 });
                btn.Background(SolidColorBrush{ winrt::Windows::UI::Color{ 0, 0, 0, 0 } });
                FontIcon icon;
                icon.FontFamily(Media::FontFamily{ L"Segoe MDL2 Assets" });
                icon.Glyph(glyph);
                icon.FontSize(11.0);
                icon.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
                btn.Content(icon);
                ToolTipService::SetToolTip(btn, winrt::box_value(hstring{ tooltip }));
                return btn;
            };

            // ⚙ reorder button (only useful with 2+ layouts, but always visible for discoverability)
            auto reorderBtn = makeHeaderBtn(L"\xE713", L"레이아웃 순서 변경");
            {
                auto weakSelf = get_weak();
                reorderBtn.Click([weakSelf](const winrt::Windows::Foundation::IInspectable&, const RoutedEventArgs&) {
                    if (auto self = weakSelf.get())
                        self->ReorderLayoutsRequested.raise(*self, hstring{});
                });
            }
            Grid::SetColumn(reorderBtn, 1);
            headerRow.Children().Append(reorderBtn);

        }
        LayoutListPanel().Children().Append(headerRow);
        if (_layoutsCollapsed) return;

        for (const auto& layout : layouts)
            LayoutListPanel().Children().Append(_BuildLayoutCard(layout));

        Border sep;
        sep.Height(1.0);
        sep.Margin({ 0, 4, 0, 0 });
        SolidColorBrush sepBrush;
        sepBrush.Color({ 45, 200, 200, 200 });
        sep.Background(sepBrush);
        LayoutListPanel().Children().Append(sep);
    }

    winrt::Windows::UI::Xaml::UIElement ProjectSidebar::_BuildLayoutCard(const ClickTerminal::Layout& layout)
    {
        auto layoutId = layout.Id;

        Border outer;
        outer.Padding({ 10, 6, 8, 6 });
        outer.Margin({ 0, 0, 0, 2 });
        outer.CornerRadius({ 6, 6, 6, 6 });
        outer.Background(SolidColorBrush{ CardColor(_activeTheme.Colors.SidebarBg, _activeTheme.IsLightMode) });

        Grid row;
        ColumnDefinition c1; c1.Width(MakeStar());
        ColumnDefinition c2; c2.Width(MakeAuto());
        ColumnDefinition c3; c3.Width(MakeAuto());
        ColumnDefinition c4; c4.Width(MakeAuto());
        row.ColumnDefinitions().Append(c1);
        row.ColumnDefinitions().Append(c2);
        row.ColumnDefinitions().Append(c3);
        row.ColumnDefinitions().Append(c4);

        TextBlock nameText;
        nameText.Text(hstring{ layout.Name });
        nameText.FontSize(12.0);
        nameText.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
        nameText.TextTrimming(TextTrimming::CharacterEllipsis);
        nameText.VerticalAlignment(VerticalAlignment::Center);
        nameText.Foreground(MakeBrush(_activeTheme.Colors.SidebarText));
        Grid::SetColumn(nameText, 0);
        row.Children().Append(nameText);

        TextBlock sizeBadge;
        sizeBadge.Text(hstring{ std::to_wstring(layout.Rows) + L"\xD7" + std::to_wstring(layout.Cols) });
        sizeBadge.FontSize(9.0);
        sizeBadge.Opacity(0.5);
        sizeBadge.VerticalAlignment(VerticalAlignment::Center);
        sizeBadge.Margin({ 4, 0, 4, 0 });
        sizeBadge.Foreground(MakeBrush(_activeTheme.Colors.SidebarText));
        Grid::SetColumn(sizeBadge, 1);
        row.Children().Append(sizeBadge);

        // ▶ Start button
        Button startBtn;
        FontIcon playIcon;
        playIcon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
        playIcon.Glyph(L"\xE768");
        playIcon.FontSize(10.0);
        playIcon.Foreground(MakeBrush(_activeTheme.Colors.SidebarText));
        startBtn.Content(playIcon);
        startBtn.Width(26);
        startBtn.Height(22);
        startBtn.Padding({ 0, 0, 0, 0 });
        startBtn.VerticalAlignment(VerticalAlignment::Center);
        startBtn.Click([layoutId, weakSelf = get_weak()](const IInspectable&, const RoutedEventArgs&) {
            if (auto self = weakSelf.get())
                self->ApplyLayoutRequested.raise(*self, hstring{ layoutId });
        });
        Grid::SetColumn(startBtn, 2);
        row.Children().Append(startBtn);

        // ⚙ Settings button
        Button gearBtn;
        FontIcon gearIcon;
        gearIcon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
        gearIcon.Glyph(L"\xE713");
        gearIcon.FontSize(10.0);
        gearIcon.Foreground(MakeBrush(_activeTheme.Colors.SidebarText));
        gearBtn.Content(gearIcon);
        gearBtn.Width(26);
        gearBtn.Height(22);
        gearBtn.Padding({ 0, 0, 0, 0 });
        gearBtn.VerticalAlignment(VerticalAlignment::Center);
        gearBtn.Margin({ 2, 0, 0, 0 });
        gearBtn.Click([layoutId, weakSelf = get_weak()](const IInspectable&, const RoutedEventArgs&) {
            if (auto self = weakSelf.get())
                self->EditLayoutRequested.raise(*self, hstring{ layoutId });
        });
        Grid::SetColumn(gearBtn, 3);
        row.Children().Append(gearBtn);

        outer.Child(row);
        return outer;
    }

    void ProjectSidebar::_Highlight(const std::wstring& id)
    {
        const auto it = _cards.find(id);
        if (it == _cards.end()) return;
        const auto& card = it->second;
        const bool current = id == _activeTerminalProjectId;
        const double vertical = _compact ? 3.0 : 8.0;
        card.BorderThickness({ current ? 3.0 : 0.0, 0, 0, 0 });
        card.BorderBrush(MakeBrush(_activeTheme.Colors.SidebarText));
        card.Padding({ current ? 7.0 : 10.0, vertical, 8, vertical });
    }

    winrt::Windows::UI::Xaml::UIElement ProjectSidebar::_BuildProjectCard(const ClickTerminal::Project& project)
    {
        auto projectId = project.Id;
        bool isActive         = _activeSessions.count(projectId) && _activeSessions.at(projectId);

        // Outer border/card — slightly lighter/darker than sidebar body based on theme
        Border outer;
        outer.Padding({ 8, 5, 8, 5 });
        outer.Margin({ 0, 0, 0, 2 });
        outer.CornerRadius({ 6, 6, 6, 6 });
        outer.Background(SolidColorBrush{ CardColor(_activeTheme.Colors.SidebarBg, _activeTheme.IsLightMode) });

        _cards.emplace(projectId, outer);
        _Highlight(projectId);

        // Title, session status, pin, actions and context. Only the path occupies row two.
        Grid nameRow;
        ColumnDefinition c1; c1.Width(MakeStar());
        ColumnDefinition c2; c2.Width(MakeAuto());
        ColumnDefinition c3; c3.Width(MakeAuto());
        nameRow.ColumnDefinitions().Append(c1);
        nameRow.ColumnDefinitions().Append(c2);
        nameRow.ColumnDefinitions().Append(c3);
        for (int i = 0; i < 3; ++i)
        {
            ColumnDefinition col;
            col.Width(MakeAuto());
            nameRow.ColumnDefinitions().Append(col);
        }
        RowDefinition top;
        top.Height(MakeAuto());
        nameRow.RowDefinitions().Append(top);
        RowDefinition bottom;
        bottom.Height(MakeAuto());
        nameRow.RowDefinitions().Append(bottom);

        TextBlock nameText;
        nameText.Text(project.Name);
        nameText.FontSize(13.0);
        nameText.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
        nameText.TextTrimming(TextTrimming::CharacterEllipsis);
        nameText.VerticalAlignment(VerticalAlignment::Center);
        nameText.Foreground(MakeBrush(_activeTheme.Colors.SidebarText));
        auto bind = [weak = get_weak(), projectId, card = winrt::make_weak(outer)](const FrameworkElement& source) {
            CTuxPaneInteraction::Attach(source, [weak, projectId, card](const auto& e, auto action) {
                if (auto self = weak.get())
                {
                    if (action == CTuxPaneInteraction::Action::Click) self->_Choose(projectId);
                    else if (self->DragProject) self->DragProject(projectId, card.get(), e, action);
                }
            });
        };
        Border jump;
        jump.Background(SolidColorBrush{ Windows::UI::Color{ 0, 0, 0, 0 } });
        jump.Child(nameText);
        bind(jump);
        ToolTipService::SetToolTip(jump, box_value(hstring{ project.Name + L"\n" + project.FolderPath + L"\n빈 PowerShell에 끌어 AI 시작" }));
        nameRow.Children().Append(jump);
        const bool folded = _collapsed[projectId] && _filter != 2;
        if (_sessions.count(projectId) && _filter != 2)
        {
            Button toggle;
            toggle.Content(box_value(hstring{ folded ? L"▸" : L"▾" }));
            toggle.Width(18);
            toggle.Height(22);
            toggle.HorizontalAlignment(HorizontalAlignment::Left);
            toggle.Padding({ 0, 0, 0, 0 });
            jump.Margin({ 21, 0, 0, 0 });
            toggle.Click([weak = get_weak(), projectId, folded](auto&&, auto&&) {
                if (auto self = weak.get())
                {
                    self->_collapsed[projectId] = !folded;
                    self->_BuildProjectList();
                }
            });
            nameRow.Children().Append(toggle);
        }

        TextBlock badge;
        badge.FontSize(11);
        badge.Margin({ 3, 0, 4, 0 });
        badge.VerticalAlignment(VerticalAlignment::Center);
        badge.Visibility(Visibility::Collapsed);
        badge.Tapped([projectId, weak = get_weak()](const IInspectable&, const Windows::UI::Xaml::Input::TappedRoutedEventArgs&) {
            if (auto self = weak.get()) self->_Choose(projectId);
        });
        _badges.emplace(projectId, badge);
        Grid::SetColumn(badge, 1);
        nameRow.Children().Append(badge);
        Button pin;
        FontIcon pinIcon;
        pinIcon.FontFamily(Media::FontFamily{ L"Segoe MDL2 Assets" });
        pinIcon.Glyph(project.Pinned ? L"\xE77A" : L"\xE718");
        pinIcon.FontSize(11);
        pin.Content(pinIcon);
        pin.Width(22);
        pin.Height(22);
        pin.Padding({ 0, 0, 0, 0 });
        pin.Opacity(project.Pinned ? 1.0 : 0.65);
        ToolTipService::SetToolTip(pin, box_value(hstring{ project.Pinned ? L"고정 해제" : L"상단 고정" }));
        pin.Click([projectId, weak = get_weak()](auto&&, auto&&) {
            if (auto self = weak.get())
            {
                auto& pm = *self->_projectManager;
                if (auto item = pm.GetProjectById(projectId))
                {
                    item->Pinned = !item->Pinned;
                    pm.UpdateProject(*item);
                    pm.SaveProjects();
                    self->_BuildProjectList();
                }
            }
        });
        Grid::SetColumn(pin, 2);
        nameRow.Children().Append(pin);

        Button menuBtn;
        FontIcon gearMenuIcon;
        gearMenuIcon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
        gearMenuIcon.Glyph(L"\xE712");
        gearMenuIcon.FontSize(10.0);
        gearMenuIcon.Foreground(MakeBrush(_activeTheme.Colors.SidebarText));
        menuBtn.Content(gearMenuIcon);
        menuBtn.Width(24);
        menuBtn.Height(22);
        menuBtn.Padding({ 0, 0, 0, 0 });
        menuBtn.VerticalAlignment(VerticalAlignment::Center);
        menuBtn.Margin({ 2, 0, 0, 0 });
        ToolTipService::SetToolTip(menuBtn, box_value(L"프로젝트 메뉴"));
        MenuFlyout actions;
        MenuFlyoutItem terminal;
        terminal.Text(L"새 터미널 열기");
        terminal.Click([projectId, weak = get_weak()](auto&&, auto&&) {
            if (auto self = weak.get()) self->OpenTerminalRequested.raise(*self, hstring{ projectId });
        });
        actions.Items().Append(terminal);
        if (isActive)
        {
            MenuFlyoutItem stop;
            stop.Text(L"이 프로젝트의 AI 모두 중지");
            stop.Click([projectId, weak = get_weak()](auto&&, auto&&) {
                if (auto self = weak.get()) self->StopAIRequested.raise(*self, hstring{ projectId });
            });
            actions.Items().Append(stop);
        }
        auto link = [&](const std::wstring& title, const std::wstring& url) {
            if (url.empty()) return;
            MenuFlyoutItem entry;
            entry.Text(hstring{ title.empty() ? url : title });
            entry.Click([url, weak = get_weak()](auto&&, auto&&) {
                if (auto self = weak.get()) self->OpenUrlRequested.raise(*self, hstring{ url });
            });
            actions.Items().Append(entry);
        };
        link(L"Dev URL", project.DevUrl);
        link(L"Deploy URL", project.DeployUrl);
        link(L"Git URL", project.GitUrl);
        for (auto port : project.Ports) link(L":" + std::to_wstring(port), L"http://localhost:" + std::to_wstring(port));
        for (const auto& url : project.Urls) link(url.Label, url.Url);
        if (!project.AIConfig.DefaultTool.empty())
        {
            MenuFlyoutItem start;
            start.Text(hstring{ L"새 AI 세션 시작 · " + project.AIConfig.DefaultTool });
            start.Click([projectId, weakSelf = get_weak()](const IInspectable&, const RoutedEventArgs&) {
                if (auto self = weakSelf.get())
                    self->StartAIRequested.raise(*self, hstring{ projectId });
            });
            actions.Items().Append(start);
        }
        MenuFlyoutItem edit;
        edit.Text(L"프로젝트 설정");
        edit.Click([projectId, weakSelf = get_weak()](const IInspectable&, const RoutedEventArgs&) {
            if (auto self = weakSelf.get())
                self->_ShowEditDialog(projectId);
        });
        actions.Items().Append(edit);
        menuBtn.Flyout(actions);

        Button play;
        FontIcon playIcon;
        playIcon.FontFamily(Media::FontFamily{ L"Segoe MDL2 Assets" });
        playIcon.Glyph(L"\xE768");
        playIcon.FontSize(11);
        play.Content(playIcon);
        play.Width(24);
        play.Height(22);
        play.Padding({ 0, 0, 0, 0 });
        play.IsEnabled(!project.AIConfig.DefaultTool.empty());
        ToolTipService::SetToolTip(play, box_value(hstring{ project.AIConfig.DefaultTool.empty() ?
            std::wstring{ L"프로젝트 설정에서 AI를 선택하세요" } : L"새 탭에서 시작 · " + project.AIConfig.DefaultTool }));
        play.Click([projectId, weak = get_weak()](auto&&, auto&&) {
            if (auto self = weak.get()) self->StartAIRequested.raise(*self, hstring{ projectId });
        });
        Grid::SetColumn(play, 3);
        nameRow.Children().Append(play);
        Grid::SetColumn(menuBtn, 4);
        nameRow.Children().Append(menuBtn);
        if (!_compact)
        {
            TextBlock pathText;
            pathText.Text(project.FolderPath);
            pathText.FontSize(10.0);
            pathText.TextTrimming(TextTrimming::CharacterEllipsis);
            pathText.Foreground(MakeBrush(_activeTheme.Colors.SidebarTextMuted));
            Grid::SetRow(pathText, 1);
            Grid::SetColumnSpan(pathText, 5);
            bind(pathText);
            nameRow.Children().Append(pathText);
        }
        if (isActive && folded)
        {
            winrt::TerminalApp::ContextMeter meter;
            meter.Margin({ 4, 0, 0, 0 });
            meter.VerticalAlignment(VerticalAlignment::Center);
            Grid::SetColumn(meter, 5);
            Grid::SetRowSpan(meter, 2);
            _meterControls.emplace(projectId, meter);
            nameRow.Children().Append(meter);
        }
        outer.Child(nameRow);
        StackPanel group;
        group.Children().Append(outer);
        _AppendSessions(projectId, group);
        return group;
    }

    safe_void_coroutine ProjectSidebar::_SettingsClicked(
        const winrt::Windows::Foundation::IInspectable& /*sender*/,
        const winrt::Windows::UI::Xaml::RoutedEventArgs& /*e*/)
    {
        DbgLog(L"[Settings] clicked");
        auto weakSelf = get_weak();

        // If a previous dialog was orphaned (e.g. window went fullscreen and popup disappeared),
        // cancel it so the XAML runtime releases the "one ContentDialog at a time" lock.
        if (_pendingSettingsOp)
        {
            DbgLog(L"[Settings] cancelling pending op");
            try { _pendingSettingsOp.Cancel(); } catch (...) {}
            _pendingSettingsOp = nullptr;
            co_await winrt::resume_after(std::chrono::milliseconds(100));
            if (!weakSelf.get()) co_return;
        }

        winrt::TerminalApp::SettingsDialog dialog{ nullptr };
        try { dialog = winrt::TerminalApp::SettingsDialog{}; }
        catch (...) { DbgLog(L"[Settings] dialog ctor threw"); co_return; }

        auto xamlRoot = this->XamlRoot();
        if (!xamlRoot) { DbgLog(L"[Settings] XamlRoot null - cannot show dialog"); co_return; }
        DbgLog(L"[Settings] showing dialog...");
        dialog.XamlRoot(xamlRoot);
        {
            auto dlgImpl = winrt::get_self<implementation::SettingsDialog>(dialog);
            dlgImpl->ApplyTheme(_activeTheme);
        }
        ApplyDarkSmoke(dialog.as<ContentDialog>());

        auto showOp = dialog.ShowAsync();
        if (auto s = weakSelf.get()) s->_pendingSettingsOp = showOp;

        ContentDialogResult result{ ContentDialogResult::None };
        try { result = co_await showOp; }
        catch (...) { if (auto s = weakSelf.get()) s->_pendingSettingsOp = nullptr; co_return; }

        auto self = weakSelf.get();
        if (!self) co_return;
        self->_pendingSettingsOp = nullptr;
        if (result != ContentDialogResult::Primary) co_return;

        ClickTerminal::CTuxSettings newSettings;
        newSettings.ProjectsConfigPath = std::wstring{ dialog.ProjectsConfigPath() };
        newSettings.SelectedThemeName  = std::wstring{ dialog.SelectedThemeName() };
        // Preserve updated custom themes from dialog
        newSettings.CustomThemes = winrt::get_self<implementation::SettingsDialog>(dialog)->GetUpdatedCustomThemes();
        newSettings.Save();
        newSettings.ApplyTerminalTheme();

        auto newTheme = newSettings.GetActiveTheme();
        self->_ApplyTheme(newTheme);
        self->CTuxThemeChanged.raise(*self, hstring{ newTheme.Name });

        self->_projectManager = std::make_unique<ClickTerminal::ProjectManager>(newSettings.ProjectsConfigPath);
        self->_projectManager->LoadProjects();
        self->_BuildProjectList();
    }

    safe_void_coroutine ProjectSidebar::_ShowDeleteConfirm(std::wstring projectId)
    {
        auto weakSelf = get_weak();
        auto theme = _activeTheme.IsLightMode ? ElementTheme::Light : ElementTheme::Dark;

        auto optProject = _projectManager->GetProjectById(projectId);
        if (!optProject) co_return;

        ContentDialog dialog;
        dialog.Title(box_value(L"프로젝트 삭제"));
        dialog.Content(box_value(hstring{ L"'" + optProject->Name + L"' 를 삭제할까요?" }));
        dialog.PrimaryButtonText(L"삭제");
        dialog.CloseButtonText(L"취소");
        dialog.DefaultButton(ContentDialogButton::Close);
        dialog.XamlRoot(this->XamlRoot());
        dialog.RequestedTheme(theme);
        ApplyDarkSmoke(dialog);

        auto result = co_await dialog.ShowAsync();

        auto self = weakSelf.get();
        if (!self) co_return;
        if (result != ContentDialogResult::Primary) co_return;

        self->_projectManager->RemoveProject(projectId);
        self->_projectManager->SaveProjects();
        self->_BuildProjectList();
    }

    safe_void_coroutine ProjectSidebar::_AddProjectClicked(
        const winrt::Windows::Foundation::IInspectable& /*sender*/,
        const winrt::Windows::UI::Xaml::RoutedEventArgs& /*e*/)
    {
        auto weakSelf = get_weak();

        // Cancel any orphaned dialog from a previous call
        if (_pendingAddProjectOp)
        {
            try { _pendingAddProjectOp.Cancel(); } catch (...) {}
            _pendingAddProjectOp = nullptr;
            co_await winrt::resume_after(std::chrono::milliseconds(100));
            if (!weakSelf.get()) co_return;
        }

        winrt::TerminalApp::AddProjectDialog dialog;
        dialog.XamlRoot(this->XamlRoot());
        dialog.RequestedTheme(_activeTheme.IsLightMode ? ElementTheme::Light : ElementTheme::Dark);
        ApplyDarkSmoke(dialog.as<ContentDialog>());

        auto showOp = dialog.ShowAsync();
        if (auto s = weakSelf.get()) s->_pendingAddProjectOp = showOp;

        ContentDialogResult result{ ContentDialogResult::None };
        try { result = co_await showOp; }
        catch (...) { if (auto s = weakSelf.get()) s->_pendingAddProjectOp = nullptr; co_return; }

        if (auto s = weakSelf.get()) s->_pendingAddProjectOp = nullptr;

        auto self = weakSelf.get();
        if (!self) co_return;

        if (result != Controls::ContentDialogResult::Primary) co_return;

        auto name    = std::wstring{ dialog.ProjectName() };
        auto folder  = std::wstring{ dialog.FolderPath() };
        auto typeStr = std::wstring{ dialog.ProjectType() };
        auto aiTool  = std::wstring{ dialog.DefaultAITool() };

        if (name.empty() || folder.empty()) co_return;

        ClickTerminal::Project project;
        project.Name       = name;
        project.FolderPath = folder;

        if (typeStr == L"app")          project.Type = ClickTerminal::ProjectType::App;
        else if (typeStr == L"ai-workflow") project.Type = ClickTerminal::ProjectType::AIWorkflow;
        else                            project.Type = ClickTerminal::ProjectType::Web;

        project.AIConfig.DefaultTool             = aiTool;
        project.AIConfig.Claude.StartCommand     = std::wstring{ dialog.ClaudeStartCommand() };
        project.AIConfig.Codex.StartCommand      = std::wstring{ dialog.CodexStartCommand() };
        project.AIConfig.Gemini.StartCommand     = std::wstring{ dialog.GeminiStartCommand() };
        project.AIConfig.AutoStartAI             = dialog.AutoStartAI();

        self->_projectManager->AddProject(std::move(project));
        self->_projectManager->SaveProjects();
        self->_BuildProjectList();
    }

    safe_void_coroutine ProjectSidebar::_OrganizeClicked(
        const winrt::Windows::Foundation::IInspectable& /*sender*/,
        const winrt::Windows::UI::Xaml::RoutedEventArgs& /*e*/)
    {
        auto weakSelf = get_weak();

        // Cancel any orphaned dialog from a previous call
        if (_pendingOrganizeOp)
        {
            try { _pendingOrganizeOp.Cancel(); } catch (...) {}
            _pendingOrganizeOp = nullptr;
            co_await winrt::resume_after(std::chrono::milliseconds(100));
            if (!weakSelf.get()) co_return;
        }

        // Snapshot current state into the dialog's injection JSON
        std::string dataJson;
        {
            Json::Value root;

            Json::Value fs(Json::arrayValue);
            for (const auto& f : _projectManager->GetFolders())
            {
                Json::Value fj;
                fj["id"]        = JsonWideToNarrow(f.Id);
                fj["name"]      = JsonWideToNarrow(f.Name);
                fj["order"]     = f.Order;
                fj["collapsed"] = f.Collapsed;
                fs.append(fj);
            }
            root["folders"] = fs;

            Json::Value ps(Json::arrayValue);
            for (const auto& p : _projectManager->GetAllProjects())
            {
                Json::Value pj;
                pj["id"]       = JsonWideToNarrow(p.Id);
                pj["name"]     = JsonWideToNarrow(p.Name);
                pj["order"]    = p.Order;
                pj["folderId"] = JsonWideToNarrow(p.FolderId);
                ps.append(pj);
            }
            root["projects"] = ps;

            Json::StreamWriterBuilder wb;
            wb["indentation"] = "";
            dataJson = Json::writeString(wb, root);
        }

        winrt::TerminalApp::ProjectOrganizerDialog dialog{ nullptr };
        try { dialog = winrt::TerminalApp::ProjectOrganizerDialog{}; }
        catch (...) { DbgLog(L"[Organize] dialog ctor threw"); co_return; }

        auto xamlRoot = this->XamlRoot();
        if (!xamlRoot) { DbgLog(L"[Organize] XamlRoot null - cannot show dialog"); co_return; }
        dialog.XamlRoot(xamlRoot);
        dialog.RequestedTheme(_activeTheme.IsLightMode ? ElementTheme::Light : ElementTheme::Dark);
        dialog.SetData(hstring{ JsonNarrowToWide(dataJson) });
        ApplyDarkSmoke(dialog.as<ContentDialog>());

        auto showOp = dialog.ShowAsync();
        if (auto s = weakSelf.get()) s->_pendingOrganizeOp = showOp;

        ContentDialogResult result{ ContentDialogResult::None };
        try { result = co_await showOp; }
        catch (...) { if (auto s = weakSelf.get()) s->_pendingOrganizeOp = nullptr; co_return; }

        if (auto s = weakSelf.get()) s->_pendingOrganizeOp = nullptr;

        auto self = weakSelf.get();
        if (!self) co_return;
        if (result != ContentDialogResult::Primary || !dialog.ShouldSave()) co_return;

        // Parse the dialog's edited state and apply through ProjectManager
        Json::Value r;
        {
            Json::CharReaderBuilder builder;
            std::string errs;
            std::istringstream ss(JsonWideToNarrow(std::wstring{ dialog.ResultJson() }));
            if (!Json::parseFromStream(builder, ss, &r, &errs))
            {
                DbgLog(L"[Organize] ResultJson parse failed");
                co_return;
            }
        }

        auto& pm = *self->_projectManager;
        const auto existingFolders = pm.GetFolders();

        // Folders: "new-N" -> AddFolder (map temp id -> real id), existing -> rename,
        // missing from result -> remove (member projects move to root).
        std::unordered_map<std::wstring, std::wstring> idMap;   // temp id -> real id
        std::unordered_map<std::wstring, bool>         kept;    // real ids present in result
        std::vector<std::wstring> folderOrder;

        for (const auto& fj : r["folders"])
        {
            const auto dlgId = JsonNarrowToWide(fj.get("id", "").asString());
            const auto name  = JsonNarrowToWide(fj.get("name", "").asString());
            if (dlgId.empty()) continue;

            std::wstring realId;
            if (dlgId.rfind(L"new-", 0) == 0)
            {
                auto created = pm.AddFolder(name.empty() ? L"새 폴더" : name);
                realId = created.Id;
                idMap[dlgId] = realId;
            }
            else
            {
                realId = dlgId;
                pm.RenameFolder(realId, name);
            }
            kept[realId] = true;
            folderOrder.push_back(realId);
        }

        for (const auto& f : existingFolders)
        {
            if (!kept.count(f.Id)) pm.RemoveFolder(f.Id);
        }
        pm.ReorderFolders(folderOrder);

        // Projects: apply folder membership + global order (result is already order asc)
        std::vector<std::wstring> projectOrder;
        for (const auto& pj : r["projects"])
        {
            const auto projId = JsonNarrowToWide(pj.get("id", "").asString());
            if (projId.empty()) continue;

            auto folderId = JsonNarrowToWide(pj.get("folderId", "").asString());
            if (auto it = idMap.find(folderId); it != idMap.end())
                folderId = it->second; // temp id -> real id
            pm.MoveProjectToFolder(projId, folderId);
            projectOrder.push_back(projId);
        }
        pm.ReorderProjects(projectOrder);

        pm.SaveProjects();
        self->_BuildProjectList();
    }

    safe_void_coroutine ProjectSidebar::_ShowEditDialog(std::wstring projectId)
    {
        auto weakSelf = get_weak();

        if (_pendingEditOp)
        {
            try { _pendingEditOp.Cancel(); } catch (...) {}
            _pendingEditOp = nullptr;
            co_await winrt::resume_after(std::chrono::milliseconds(100));
            if (!weakSelf.get()) co_return;
        }

        auto optProject = _projectManager->GetProjectById(projectId);
        if (!optProject) co_return;

        winrt::TerminalApp::AddProjectDialog dialog;
        dialog.XamlRoot(this->XamlRoot());
        dialog.RequestedTheme(_activeTheme.IsLightMode ? ElementTheme::Light : ElementTheme::Dark);
        ApplyDarkSmoke(dialog.as<ContentDialog>());

        winrt::hstring typeStr = L"web";
        if (optProject->Type == ClickTerminal::ProjectType::App)             typeStr = L"app";
        else if (optProject->Type == ClickTerminal::ProjectType::AIWorkflow) typeStr = L"ai-workflow";

        winrt::get_self<implementation::AddProjectDialog>(dialog)->SetInitialValues(
            hstring{ optProject->Name },
            hstring{ optProject->FolderPath },
            typeStr,
            hstring{ optProject->AIConfig.DefaultTool },
            hstring{ optProject->AIConfig.Claude.StartCommand },
            hstring{ optProject->AIConfig.Codex.StartCommand },
            hstring{ optProject->AIConfig.Gemini.StartCommand },
            optProject->AIConfig.AutoStartAI,
            hstring{ optProject->DevUrl },
            hstring{ optProject->DeployUrl },
            hstring{ optProject->GitUrl }
        );

        auto showOp = dialog.ShowAsync();
        if (auto s = weakSelf.get()) s->_pendingEditOp = showOp;

        ContentDialogResult result{ ContentDialogResult::None };
        try { result = co_await showOp; }
        catch (...) { if (auto s = weakSelf.get()) s->_pendingEditOp = nullptr; co_return; }

        if (auto s = weakSelf.get()) s->_pendingEditOp = nullptr;

        auto self = weakSelf.get();
        if (!self) co_return;

        // Delete button (secondary) — confirm then remove
        if (result == ContentDialogResult::Secondary)
        {
            ContentDialog confirmDlg;
            confirmDlg.Title(box_value(L"프로젝트 삭제"));
            confirmDlg.Content(box_value(hstring{ L"'" + optProject->Name + L"' 를 삭제할까요?" }));
            confirmDlg.PrimaryButtonText(L"삭제");
            confirmDlg.CloseButtonText(L"취소");
            confirmDlg.DefaultButton(ContentDialogButton::Close);
            confirmDlg.XamlRoot(self->XamlRoot());
            confirmDlg.RequestedTheme(_activeTheme.IsLightMode ? ElementTheme::Light : ElementTheme::Dark);
            ApplyDarkSmoke(confirmDlg);
            auto confirmResult = co_await confirmDlg.ShowAsync();
            if (auto s = weakSelf.get(); s && confirmResult == ContentDialogResult::Primary)
            {
                s->_projectManager->RemoveProject(projectId);
                s->_projectManager->SaveProjects();
                s->_BuildProjectList();
            }
            co_return;
        }

        if (result != ContentDialogResult::Primary) co_return;

        auto project = *optProject;
        project.Name       = std::wstring{ dialog.ProjectName() };
        project.FolderPath = std::wstring{ dialog.FolderPath() };

        auto typeStr2 = std::wstring{ dialog.ProjectType() };
        if      (typeStr2 == L"app")          project.Type = ClickTerminal::ProjectType::App;
        else if (typeStr2 == L"ai-workflow")  project.Type = ClickTerminal::ProjectType::AIWorkflow;
        else                                  project.Type = ClickTerminal::ProjectType::Web;

        project.AIConfig.DefaultTool         = std::wstring{ dialog.DefaultAITool() };
        project.AIConfig.Claude.StartCommand = std::wstring{ dialog.ClaudeStartCommand() };
        project.AIConfig.Codex.StartCommand  = std::wstring{ dialog.CodexStartCommand() };
        project.AIConfig.Gemini.StartCommand = std::wstring{ dialog.GeminiStartCommand() };
        project.AIConfig.AutoStartAI         = dialog.AutoStartAI();
        project.DevUrl    = std::wstring{ dialog.DevUrl() };
        project.DeployUrl = std::wstring{ dialog.DeployUrl() };
        project.GitUrl    = std::wstring{ dialog.GitUrl() };

        self->_projectManager->UpdateProject(project);
        self->_projectManager->SaveProjects();
        self->_BuildProjectList();
    }

}
