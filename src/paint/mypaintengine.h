#ifndef PRISMA_PAINT_MYPAINTENGINE_H
#define PRISMA_PAINT_MYPAINTENGINE_H

#include "paint/brushengine.h"

#include <memory>
#include <string>

namespace prisma {

// The MyPaint brush engine: libmypaint under our BrushEngine, the second engine
// next to the classic one. It spaces and sizes its own dabs and reads the canvas
// as it goes, so it takes the stroke's samples and paints the layer itself,
// through a surface that reads and writes the layer's tiles copy-on-write, so a
// smudge samples what the layer holds and what the stroke has added. The whole
// stroke is one step of history.
//
// The C types stay behind a pimpl, so this header is no different to the rest of
// the paint core and nobody else needs libmypaint's headers.
class MyPaintEngine : public BrushEngine
{
public:
    MyPaintEngine();
    ~MyPaintEngine() override;

    const char *id() const override;
    bool needsSamples() const override;
    void begin(const StrokeContext &context) override;
    void sample(const StrokeSample &sample) override;
    void end() override;

    // The brush, as a .myb's JSON. Empty keeps libmypaint's own defaults.
    void setSettings(const std::string &settings) override;

    // Opaque; the engine's state and libmypaint's C types live in the .cpp.
    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace prisma

#endif // PRISMA_PAINT_MYPAINTENGINE_H
