#ifndef PRISMA_PAINT_INTRECT_H
#define PRISMA_PAINT_INTRECT_H

namespace prisma {

// Half-open pixel rectangle: [x0, x1) x [y0, y1).
struct IntRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;

    bool empty() const { return x1 <= x0 || y1 <= y0; }

    void add(int x, int y) {
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + 1 > x1) x1 = x + 1;
        if (y + 1 > y1) y1 = y + 1;
    }

    void merge(const IntRect& r) {
        if (r.empty()) return;
        if (empty()) {   // a default rect must not drag the origin into the union
            *this = r;
            return;
        }
        if (r.x0 < x0) x0 = r.x0;
        if (r.y0 < y0) y0 = r.y0;
        if (r.x1 > x1) x1 = r.x1;
        if (r.y1 > y1) y1 = r.y1;
    }
};

} // namespace prisma

#endif // PRISMA_PAINT_INTRECT_H
