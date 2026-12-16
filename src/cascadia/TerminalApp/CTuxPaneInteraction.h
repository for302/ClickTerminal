#pragma once

#include "Tab.h"

namespace winrt::TerminalApp::implementation::CTuxPaneInteraction
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    using winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation;
    inline constexpr wchar_t DragFormat[] = L"ClickTerminal.Pane";

    // The private format prevents a drop into a terminal from pasting a title or command.
    // The actual source stays on the tab; the OS drag payload never holds a pane.
    inline void Attach(const Xaml::Controls::Border& card,
                       const Xaml::Controls::TextBlock& title,
                       const winrt::weak_ref<winrt::TerminalApp::Tab>& weakTab,
                       const std::shared_ptr<Pane>& originalPane)
    {
        // Closing a sibling or splitting a leaf may move its terminal into a new Pane.
        const auto resolvePane = [initial = std::weak_ptr<Pane>{ originalPane },
                                  control = winrt::make_weak(originalPane->GetTerminalControl())](
                                     const winrt::TerminalApp::Tab& tab) -> std::shared_ptr<Pane> {
            const auto ctrl = control.get();
            if (!ctrl || !tab) return {};
            if (auto pane = initial.lock(); pane && pane->GetContent() && pane->GetTerminalControl() == ctrl)
            {
                return pane;
            }
            if (auto root = winrt::get_self<Tab>(tab)->GetRootPane())
            {
                return root->_FindPane([&](const auto& leaf) {
                    return leaf->GetContent() && leaf->GetTerminalControl() == ctrl;
                });
            }
            return {};
        };

        title.CanDrag(true);
        title.DragStarting([weakTab, resolvePane](const auto&, const Xaml::DragStartingEventArgs& e) {
            const auto tab = weakTab.get();
            const auto pane = resolvePane(tab);
            if (!tab || !pane || !pane->GetContent())
            {
                e.Cancel(true);
                return;
            }
            auto impl = winrt::get_self<Tab>(tab);
            if (impl->GetLeafPaneCount() < 2 || impl->IsZoomed())
            {
                e.Cancel(true);
                return;
            }
            impl->CTuxDragSource = pane;
            e.Data().SetData(DragFormat, winrt::box_value(true));
            e.Data().RequestedOperation(DataPackageOperation::Move);
        });
        title.DropCompleted([weakTab](const auto&, const auto&) {
            if (auto tab = weakTab.get())
            {
                winrt::get_self<Tab>(tab)->CTuxDragSource.reset();
            }
        });
        title.DoubleTapped([weakTab, resolvePane](const auto&, const Xaml::Input::DoubleTappedRoutedEventArgs& e) {
            const auto tab = weakTab.get();
            const auto pane = resolvePane(tab);
            if (!tab || !pane || !pane->Id()) return;
            auto impl = winrt::get_self<Tab>(tab);
            if (impl->GetLeafPaneCount() > 1 && (impl->IsZoomed() || impl->FocusPane(*pane->Id())))
            {
                e.Handled(true);
                impl->ToggleZoom();
            }
        });

        card.AllowDrop(true);
        card.DragOver([weakTab, resolvePane](const winrt::Windows::Foundation::IInspectable& sender, const Xaml::DragEventArgs& e) {
            if (!e.DataView().Contains(DragFormat)) return;
            const auto tab = weakTab.get();
            const auto target = resolvePane(tab);
            if (!tab || !target || !target->GetContent()) return;
            const auto source = winrt::get_self<Tab>(tab)->CTuxDragSource.lock();
            if (source && source != target && source->GetContent())
            {
                sender.as<Xaml::Controls::Border>().Opacity(0.65);
                e.AcceptedOperation(DataPackageOperation::Move);
                e.Handled(true);
            }
        });
        card.DragLeave([](const winrt::Windows::Foundation::IInspectable& sender, const auto&) {
            sender.as<Xaml::Controls::Border>().Opacity(1.0);
        });
        card.Drop([weakTab, resolvePane](const winrt::Windows::Foundation::IInspectable& sender, const Xaml::DragEventArgs& e) {
            sender.as<Xaml::Controls::Border>().Opacity(1.0);
            if (!e.DataView().Contains(DragFormat)) return;
            e.Handled(true);
            const auto tab = weakTab.get();
            const auto target = resolvePane(tab);
            if (!tab || !target || !target->GetContent()) return;
            auto impl = winrt::get_self<Tab>(tab);
            const auto source = impl->CTuxDragSource.lock();
            impl->CTuxDragSource.reset();
            if (source && source->GetContent() && impl->CTuxSwapPanes(source, target))
            {
                e.AcceptedOperation(DataPackageOperation::Move);
                if (const auto id = source->Id()) impl->FocusPane(*id);
            }
        });
    }
}
