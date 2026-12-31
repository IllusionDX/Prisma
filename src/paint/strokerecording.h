#ifndef PRISMA_PAINT_STROKERECORDING_H
#define PRISMA_PAINT_STROKERECORDING_H

#include "paint/painter.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace prisma {

// A stroke as the painter was given it, read back from the recording a traced run leaves: the
// brush and the engine it was painted with, and every call in order. Playing it back through
// the same painter is what lets a stroke that came out wrong be looked at again without a
// hand on the tablet - and taken apart, because nothing about it is guessed.
struct RecordedCall {
    char kind = 0;   // 'b' begin, 'm' move, 'l' lift, 'f' finish
    float x = 0.0f, y = 0.0f, pressure = 0.0f, time = 0.0f;
};

struct RecordedStroke {
    std::string engine = "prisma.classic";
    std::string settings;
    uint32_t color = 0xFF000000u;
    bool erase = false;
    float size = 24.0f, hardness = 0.89f, opacity = 1.0f, spacing = 0.15f;
    int antialias = 2;
    int stabilizer = 0, taper = 0;
    bool adjustBySpeed = false;
    int spline = 1;   // 0 uniform, 1 centripetal
    int width = 1600, height = 1200;
    std::vector<RecordedCall> calls;

    // The brush and the engine, as the recorded run had them: the preset the program happens
    // to be showing is not what painted this stroke.
    void apply(Painter &painter) const {
        painter.engineId = engine;
        painter.engineSettings = settings;
        painter.brush.size = size;
        painter.brush.hardness = hardness;
        painter.brush.opacity = opacity;
        painter.brush.spacing = spacing;
        painter.brush.antialias = antialias;
        painter.stabilizer = stabilizer;
        painter.taper = taper;
        painter.adjustBySpeed = adjustBySpeed;
        painter.spline = spline == 0 ? SplineKind::Uniform : SplineKind::Centripetal;
    }
};

// Plays one back onto a document, through the painter the same way the run did.
inline void replayStroke(const RecordedStroke &stroke, Document &doc, Painter &painter) {
    stroke.apply(painter);
    for (const RecordedCall &call : stroke.calls) {
        switch (call.kind) {
        case 'b':
            painter.begin(doc, call.x, call.y, call.pressure, stroke.color, stroke.erase,
                          call.time);
            break;
        case 'm':
            painter.move(call.x, call.y, call.pressure, call.time);
            break;
        case 'l':
            painter.lift();
            break;
        case 'f':
            painter.finish();
            break;
        default:
            break;
        }
    }
}

// Reads a recording: one stroke per `stroke` line, the engine's file on the `settings` line
// under it, and the calls from there to its `finish`.
inline bool readRecordedStrokes(const std::string &path, std::vector<RecordedStroke> &out) {
    FILE *file = std::fopen(path.c_str(), "r");
    if (!file) return false;

    char buffer[8192];
    while (std::fgets(buffer, sizeof buffer, file)) {
        std::string line = buffer;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty()) continue;

        if (line.rfind("stroke ", 0) == 0) {
            out.emplace_back();
            RecordedStroke &stroke = out.back();
            const char *cursor = line.c_str() + 7;
            while (*cursor) {
                const char *eq = std::strchr(cursor, '=');
                if (!eq) break;
                const std::string key(cursor, size_t(eq - cursor));
                const char *start = eq + 1;
                const char *end = start;
                while (*end && *end != ' ') ++end;
                const std::string text(start, size_t(end - start));
                const double number = std::strtod(text.c_str(), nullptr);
                if (key == "engine") stroke.engine = text;
                else if (key == "color") stroke.color = uint32_t(std::strtoul(text.c_str(), nullptr, 16));
                else if (key == "erase") stroke.erase = number != 0.0;
                else if (key == "size") stroke.size = float(number);
                else if (key == "hardness") stroke.hardness = float(number);
                else if (key == "opacity") stroke.opacity = float(number);
                else if (key == "spacing") stroke.spacing = float(number);
                else if (key == "antialias") stroke.antialias = int(number);
                else if (key == "stab") stroke.stabilizer = int(number);
                else if (key == "taper") stroke.taper = int(number);
                else if (key == "adjust") stroke.adjustBySpeed = number != 0.0;
                else if (key == "spline") stroke.spline = int(number);
                else if (key == "doc") std::sscanf(text.c_str(), "%dx%d", &stroke.width, &stroke.height);
                cursor = *end ? end + 1 : end;
            }
            continue;
        }
        if (out.empty()) continue;
        RecordedStroke &stroke = out.back();

        if (line.rfind("settings ", 0) == 0) {
            stroke.settings = line.substr(9);
            continue;
        }
        if (line == "lift") {
            stroke.calls.push_back(RecordedCall{'l', 0, 0, 0, 0});
            continue;
        }
        if (line == "finish") {
            stroke.calls.push_back(RecordedCall{'f', 0, 0, 0, 0});
            continue;
        }
        RecordedCall call;
        if (std::sscanf(line.c_str(), "begin %f %f %f %f", &call.x, &call.y, &call.pressure,
                        &call.time) == 4)
            call.kind = 'b';
        else if (std::sscanf(line.c_str(), "move %f %f %f %f", &call.x, &call.y, &call.pressure,
                             &call.time) == 4)
            call.kind = 'm';
        else
            continue;
        stroke.calls.push_back(call);
    }
    std::fclose(file);
    return !out.empty();
}

} // namespace prisma

#endif // PRISMA_PAINT_STROKERECORDING_H
