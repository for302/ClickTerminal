// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "ContextMeter.h"
#include "ContextMeter.g.cpp"

using namespace winrt;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Shapes;
using namespace winrt::Windows::UI::Xaml::Media;

namespace winrt::TerminalApp::implementation
{
    ContextMeter::ContextMeter()
    {
        InitializeComponent();
    }

    void ContextMeter::SetUsage(uint32_t usedTokens, uint32_t totalTokens)
    {
        const double ratio = totalTokens ? std::min(1.0, static_cast<double>(usedTokens) / totalTokens) : 0.0;
        const auto pct = static_cast<unsigned>(ratio * 100 + 0.5);
        RatioLabel().Text(totalTokens ? hstring{ std::to_wstring(pct) + L"%" } : hstring{ L"–" });
        Ring().Visibility(ratio > 0 ? Visibility::Visible : Visibility::Collapsed);
        Ring().Stroke(SolidColorBrush{ ratio >= 0.9 ? Color{ 255, 240, 85, 90 } :
                                       ratio >= 0.7 ? Color{ 255, 235, 164, 43 } : Color{ 255, 43, 182, 163 } });
        // Dash lengths are multiples of the stroke thickness on the 29px centerline.
        DoubleCollection dash;
        dash.Append(ratio * 29.0 * 3.141592653589793 / 3.0);
        dash.Append(40.0);
        Ring().StrokeDashArray(dash);
    }

    void ContextMeter::Reset()
    {
        SetUsage(0, 0);
    }
}
