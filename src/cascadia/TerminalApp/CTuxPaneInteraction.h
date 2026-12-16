#pragma once
#include "CTuxPaneGeometry.h"

// Keep drags inside this window. Pointer capture works over the terminal body
// without the system file/text drop handlers or elevated OLE drag restrictions.
namespace winrt::TerminalApp::implementation::CTuxPaneInteraction
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    using Args = Xaml::Input::PointerRoutedEventArgs;
    enum class Action { Click, Hover, Drop, Cancel };
    using Handler = std::function<void(const Args&, Action)>;

    inline void Attach(const Xaml::FrameworkElement& element, Handler handle)
    {
        struct Gesture
        {
            std::optional<uint32_t> id;
            winrt::Windows::Foundation::Point start{};
            bool moved{};
        };
        auto g = std::make_shared<Gesture>();
        element.PointerPressed([g](const auto& sender, const Args& e) {
            auto src = sender.template as<Xaml::FrameworkElement>();
            const auto point = e.GetCurrentPoint(src);
            if (g->id || !point.Properties().IsLeftButtonPressed() || !src.CapturePointer(e.Pointer())) return;
            g->start = point.Position();
            g->id = e.Pointer().PointerId();
            g->moved = false;
            e.Handled(true);
        });
        element.PointerMoved([g, handle](const auto& sender, const Args& e) {
            const auto src = sender.template as<Xaml::FrameworkElement>();
            if (!g->id || g->id != e.Pointer().PointerId()) return;
            if (::GetAsyncKeyState(VK_ESCAPE) & 0x8000)
            {
                src.ReleasePointerCapture(e.Pointer());
                return;
            }
            const auto point = e.GetCurrentPoint(src).Position();
            if (!g->moved && !ClickTerminal::PaneGeometry::Dragged(g->start, point)) return;
            g->moved = true;
            e.Handled(true);
            handle(e, Action::Hover);
        });
        element.PointerReleased([g, handle](const auto& sender, const Args& e) {
            if (!g->id || g->id != e.Pointer().PointerId()) return;
            g->id.reset();
            e.Handled(true);
            const auto src = sender.template as<Xaml::FrameworkElement>();
            const bool dragged = g->moved || ClickTerminal::PaneGeometry::Dragged(g->start, e.GetCurrentPoint(src).Position());
            src.ReleasePointerCapture(e.Pointer());
            handle(e, (::GetAsyncKeyState(VK_ESCAPE) & 0x8000) ? Action::Cancel : dragged ? Action::Drop : Action::Click);
        });
        auto cancel = [g, handle](const auto&, const Args& e) {
            if (!g->id || g->id != e.Pointer().PointerId()) return;
            g->id.reset();
            handle(e, Action::Cancel);
        };
        element.PointerCaptureLost(cancel);
        element.PointerCanceled(cancel);
    }
}
