#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <winrt/base.h>
#include <cassert>
#include <iostream>
#include "../src/cascadia/TerminalApp/CTuxPaneGeometry.h"
#include "../src/cascadia/TerminalApp/CTuxDrop.h"

int main()
{
    using namespace ClickTerminal::PaneGeometry;
    struct Point { float X, Y; };
    struct Rect { float X, Y, Width, Height; };
    struct Slot { int Row, Col, connection; };
    for (float scale : { 1.0f, 1.25f, 1.5f, 2.0f })
    {
        POINT begin{ -1200, 500 };
        POINT end{ begin.x + static_cast<LONG>(400 * scale), begin.y - static_cast<LONG>(200 * scale) };
        auto pos = PointerPosition(Point{ 20, 250 }, begin, end, scale);
        assert(pos.X == 420 && pos.Y == 50);
    }
    assert(!Dragged(Point{1,1}, Point{5,5}));
    assert(Dragged(Point{10,10}, Point{5,10}));
    assert(Dragged(Point{0,0}, Point{0,5}));
    assert(PreviewOffset(20, 200, 800) == 34);
    assert(PreviewOffset(799, 200, 800) == 585);
    assert(PreviewOffset(20, 200, 100) == 0);
    for (int i = 0; i < 6; ++i)
    {
        const Rect r{ 400.f * (i % 3), 260.f * (i / 3), 400, 260 };
        assert(DropZone(Point{r.X + 200, r.Y + 130}, r) == Zone::Center);
        assert(DropZone(Point{r.X + 12, r.Y + 130}, r) == Zone::Left);
        assert(DropZone(Point{r.X + 395, r.Y + 130}, r) == Zone::Right);
        assert(DropZone(Point{r.X + 200, r.Y + 5}, r) == Zone::Top);
        assert(DropZone(Point{r.X + 200, r.Y + 255}, r) == Zone::Bottom);
        assert(DropBounds(r, Zone::Right).X == r.X + 200);
        assert(DropBounds(r, Zone::Bottom).Y == r.Y + 130);
        assert(DropBounds(r, Zone::Top).Height == 130);
        assert(DropBounds(r, Zone::Left).Width == 200);
    }
    for (int n : {2,3})
    {
        for (int i = 0; i < n*n; ++i)
        {
            for (int j = 0; j < n*n; ++j)
            {
                Slot a{i/n,i%n,i}, b{j/n,j%n,j};
                Rect rect{b.Col * 200.5f, b.Row * 150.5f, 200.5f,150.5f};
                assert(Contains(Point{rect.X,rect.Y},rect));
                assert(Contains(Point{rect.X+100,rect.Y+100},rect));
                assert(!Contains(Point{rect.X+rect.Width,rect.Y},rect));
                assert(!Contains(Point{rect.X,rect.Y+rect.Height},rect));
                Exchange(a,b);
                assert(a.connection == i && b.connection == j);
                assert(a.Row*n+a.Col == j && b.Row*n+b.Col == i);
            }
        }
    }
    using namespace ClickTerminal::Drop;
    assert(WithIdleHandler(L"cmd.exe") == L"cmd.exe");
    assert(WithIdleHandler(L"pwsh -File run.ps1") == L"pwsh -File run.ps1");
    assert(WithIdleHandler(L"pwsh -NoLogo").size() > 500);
    assert(WithIdleHandler(L"\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\"").size() > 500);
    Mailbox box{};
    assert(!box.Ready());
    box.heartbeat = Mailbox::Now();
    box.inputLength = 1;
    assert(!box.Submit(L"D:\\Test", L"codex"));
    box.inputLength = 0;
    assert(!box.Submit(L"D:\\Test", L"codex\r\nbad"));
    assert(box.Submit(L"D:\\한 글", L"codex"));
    assert(box.state == 1 && box.deadline > box.heartbeat);
    assert(!box.Submit(L"D:\\Test", L"claude"));
    assert(std::wstring(box.data,box.pathBytes/2) == L"D:\\한 글");
    assert(box.data[box.pathBytes/2] == 0);
    assert(!box.CanDispatch());
    box.state = 2; // Legacy shell already issued the command. Never submit twice.
    assert(!box.CanDispatch());
    box.state = 4;
    assert(box.CanDispatch());
    box.inputLength = 1;
    assert(!box.CanDispatch());
    box.inputLength = 0;
    box.deadline = 0;
    assert(!box.CanDispatch());
    std::cout << "PASS: drag threshold, 2x2/3x3 bounds and swaps, shell selection, idle, Unicode and duplicate guards\n";
}
