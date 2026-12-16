#pragma once
#include <cmath>
#include <utility>

namespace ClickTerminal::PaneGeometry
{
    template<typename Point>
    bool Dragged(Point start, Point end)
    {
        return std::abs(end.X - start.X) >= 5 || std::abs(end.Y - start.Y) >= 5;
    }

    template<typename Point, typename Pixel>
    Point PointerPosition(Point start, Pixel initial, Pixel current, float scale)
    {
        return { start.X + (current.x - initial.x) / scale, start.Y + (current.y - initial.y) / scale };
    }

    template<typename Point, typename Rect>
    bool Contains(Point p, Rect r)
    {
        return p.X >= r.X && p.Y >= r.Y && p.X < r.X + r.Width && p.Y < r.Y + r.Height;
    }

    inline double PreviewOffset(double pointer, double size, double limit)
    {
        // Stay on the other side of the pointer when close to an edge.
        const double offset = pointer + size + 14 <= limit ? pointer + 14 : pointer - size - 14;
        return offset < 0 || limit <= size ? 0 : offset > limit - size ? limit - size : offset;
    }

    template<typename Slot>
    void Exchange(Slot& first, Slot& second)
    {
        // Projects, nicknames and connections follow their panes. Only the grid
        // coordinates move, including for non-adjacent or diagonally opposite panes.
        std::swap(first.Row, second.Row);
        std::swap(first.Col, second.Col);
    }
}
