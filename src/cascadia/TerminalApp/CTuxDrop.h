#pragma once

#include <string>
#include <wil/resource.h>

namespace ClickTerminal::Drop
{
    // The shell owns a per-connection mailbox. Only a
    // PSReadLine idle callback with an empty buffer may consume a fresh request.
    // Offsets: state (0 free, 1 pending, 4 folder ready, 3 failed), input present,
    // heartbeat, deadline, path length, reserved, UTF-16 path. The command stays in the app.
    inline constexpr wchar_t Bootstrap[] = LR"PS( -NoExit -Command "& {
try {
Import-Module PSReadLine -ErrorAction Stop;
$global:__ctuxMap = [IO.MemoryMappedFiles.MemoryMappedFile]::CreateNew(('Local\CTuxDrop.' + ([guid]$env:WT_SESSION).ToString('D') + '.' + $PID),32768);
$global:__ctuxView = $global:__ctuxMap.CreateViewAccessor();
Register-EngineEvent PowerShell.OnIdle -Action {
$v = $global:__ctuxView;
try {
$line = ''; $cursor = 0;
[Microsoft.PowerShell.PSConsoleReadLine]::GetBufferState([ref]$line,[ref]$cursor);
$now = [DateTime]::UtcNow.ToFileTimeUtc();
$v.Write(4,[int]$line.Length); $v.Write(8,[long]$now);
if ($v.ReadInt32(0) -ne 1) { return };
if ($line.Length -or $now -gt $v.ReadInt64(16) -or $Host.Name -ne 'ConsoleHost' -or $NestedPromptLevel -gt 0) { throw 'busy' };
$n = $v.ReadInt32(24);
if ($n -le 0 -or $n -gt 32736 -or ($n -band 1)) { throw 'length' };
$b = [byte[]]::new($n); $null = $v.ReadArray(32,$b,0,$n);
$dir = [Text.Encoding]::Unicode.GetString($b);
if (![IO.Directory]::Exists($dir)) { throw 'invalid' };
if ($v.ReadInt32(0) -ne 1 -or [DateTime]::UtcNow.ToFileTimeUtc() -gt $v.ReadInt64(16)) { throw 'expired' };
Microsoft.PowerShell.Management\Set-Location -LiteralPath $dir -ErrorAction Stop;
[Microsoft.PowerShell.PSConsoleReadLine]::GetBufferState([ref]$line,[ref]$cursor);
if ($line.Length -or $v.ReadInt32(0) -ne 1 -or [DateTime]::UtcNow.ToFileTimeUtc() -gt $v.ReadInt64(16)) { throw 'busy' };
$v.Write(8,[DateTime]::UtcNow.ToFileTimeUtc()); $v.Write(0,[int]4);
} catch { if ($v.ReadInt32(0) -eq 1) { $v.Write(0,[int]3) } }
} | Out-Null;
} catch {}
}")PS";

    inline winrt::hstring WithIdleHandler(const winrt::hstring& original)
    {
        // Never append a script to a custom command, a file invocation, or a nested shell.
        int count{};
        wil::unique_hlocal_ptr<wchar_t*> args{ CommandLineToArgvW(original.c_str(), &count) };
        if (!args || !count || original.empty()) return original;
        std::wstring_view exe{ args.get()[0] };
        exe.remove_prefix(exe.find_last_of(L"\\/") + 1);
        if (_wcsicmp(exe.data(), L"pwsh.exe") && _wcsicmp(exe.data(), L"pwsh") &&
            _wcsicmp(exe.data(), L"powershell.exe") && _wcsicmp(exe.data(), L"powershell")) return original;
        for (int i = 1; i < count; ++i)
            if (_wcsicmp(args.get()[i], L"-NoLogo")) return original;
        std::wstring cmd{ original };
        for (const auto c : std::wstring_view{ Bootstrap }) cmd += c == L'\n' || c == L'\r' ? L' ' : c;
        return winrt::hstring{ cmd };
    }

    struct Mailbox
    {
        volatile LONG state;
        int32_t inputLength;
        int64_t heartbeat, deadline;
        uint32_t pathBytes, reserved;
        wchar_t data[16368];

        static int64_t Now()
        {
            FILETIME time{};
            GetSystemTimeAsFileTime(&time);
            return (static_cast<int64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
        }
        bool Ready() const
        {
            const auto age = Now() - heartbeat;
            return state == 0 && age >= 0 && age < 15000000 && !inputLength;
        }
        bool CanDispatch() const
        {
            const auto now = Now();
            return state == 4 && now <= deadline && !inputLength && now >= heartbeat && now - heartbeat < 5000000;
        }
        bool Submit(const std::wstring& path, const std::wstring& command)
        {
            if (!Ready() || path.empty() || command.empty() || path.size() > std::size(data) ||
                command.find_first_of(L"\r\n\0", 0, 3) != std::wstring::npos) return false;
            pathBytes = static_cast<uint32_t>(path.size() * sizeof(wchar_t));
            memcpy(data, path.data(), pathBytes);
            deadline = Now() + 20000000;
            return InterlockedCompareExchange(&state, 1, 0) == 0;
        }
    };
    static_assert(sizeof(Mailbox) == 32768);

    struct Channel
    {
        wil::unique_handle file;
        wil::unique_mapview_ptr<Mailbox> view;
        Channel(const winrt::guid& id, DWORD pid)
        {
            wchar_t guid[39]{};
            if (!StringFromGUID2(id, guid, 39)) return;
            std::wstring name{ guid + 1, 36 };
            CharLowerBuffW(name.data(), 36);
            name = L"Local\\CTuxDrop." + name + L"." + std::to_wstring(pid);
            file.reset(OpenFileMappingW(FILE_MAP_WRITE, FALSE, name.c_str()));
            if (file) view.reset(static_cast<Mailbox*>(MapViewOfFile(file.get(), FILE_MAP_WRITE, 0, 0, sizeof(Mailbox))));
        }
    };
}
