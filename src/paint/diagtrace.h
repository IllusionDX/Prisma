#ifndef PRISMA_PAINT_DIAGTRACE_H
#define PRISMA_PAINT_DIAGTRACE_H

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace prisma {

// Caveman diagnostics for the painting path: with PRISMA_INPUT_TRACE set, every stage
// the input goes through - the pen filter's answer, the points the walk hands an engine, the
// call into libmypaint and the state it ended in, and each dab it draws - is written to
// %TEMP%/prisma-input-trace.log, beside the lines the canvas writes there. Off by
// default, and nothing is built when off; the budget keeps one run's log readable.
//
// The canvas is the one that reads the environment, because that is where it is known to be
// read right, and it says so here: the whole path then agrees, whatever the C runtime this
// half of the program happens to have been given.
inline bool &strokeTraceFlag() {
    static bool on = std::getenv("PRISMA_INPUT_TRACE") != nullptr;
    return on;
}

inline bool strokeTraceOn() { return strokeTraceFlag(); }

// The recorder is asked for separately: a test run that traces its own strokes would otherwise
// write over the recording a real run left behind.
inline bool &strokeRecordFlag() {
    static bool on = std::getenv("PRISMA_RECORD") != nullptr;
    return on;
}

inline bool strokeRecordOn() { return strokeRecordFlag(); }

// One line, whatever the text was: the recording is read back a line at a time.
inline std::string strokeRecordLine(const std::string &text) {
    std::string out = text;
    for (char &c : out)
        if (c == '\n' || c == '\r') c = ' ';
    return out;
}

// The stroke recorder: every call the painter is given, in order, with the brush and engine it
// was given them with, so a stroke can be played back exactly instead of guessed at. It lives
// in a file of its own, one line per call, and starts a fresh one each run.
inline void strokeRecord(int &budget, const char *format, ...) {
    if (budget <= 0 || !strokeRecordOn()) return;
    --budget;

    static FILE *file = [] {
        const char *dir = std::getenv("TEMP");
        if (!dir) dir = std::getenv("TMP");
        const std::string path =
            std::string(dir ? dir : ".") + "/prisma-strokes.txt";
        return std::fopen(path.c_str(), "w");
    }();
    if (!file) return;

    char line[8192];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    std::fputs(line, file);
    std::fputc('\n', file);
    std::fflush(file);
}

inline void strokeTrace(int &budget, const char *format, ...) {
    if (budget <= 0 || !strokeTraceOn()) return;
    --budget;

    static FILE *file = [] {
        const char *dir = std::getenv("TEMP");
        if (!dir) dir = std::getenv("TMP");
        const std::string path =
            std::string(dir ? dir : ".") + "/prisma-input-trace.log";
        return std::fopen(path.c_str(), "a");
    }();

    char line[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);

    if (file) {
        std::fputs(line, file);
        std::fputc('\n', file);
        std::fflush(file);
    }
    std::fputs(line, stderr);
    std::fputc('\n', stderr);
}

} // namespace prisma

#endif // PRISMA_PAINT_DIAGTRACE_H
