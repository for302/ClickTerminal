// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ContextMeter.g.h"

namespace winrt::TerminalApp::implementation
{
    struct ContextMeter : ContextMeterT<ContextMeter>
    {
        ContextMeter();

        void SetUsage(uint32_t usedTokens, uint32_t totalTokens);
        void Reset();

    };
}

namespace winrt::TerminalApp::factory_implementation
{
    BASIC_FACTORY(ContextMeter);
}
