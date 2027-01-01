// Headless checks for the Clip Studio reader: a .sut is a SQLite database, so the
// fixture here is one built by hand - the tables, a dynamic record and a material
// archive - and the read has to come back as the brush it describes.

#include "paint/parser/sut/sutbrush.h"
#include "paint/parser/sut/sutfile.h"

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace prisma;

namespace {

int g_failures = 0;

void check(bool condition, const std::string &what)
{
    if (condition)
        std::printf("ok   %s\n", what.c_str());
    else {
        std::printf("FAIL %s\n", what.c_str());
        ++g_failures;
    }
}

// ---- building the fixture ----

std::string bigEndian32(uint32_t value)
{
    std::string out(4, '\0');
    for (int i = 0; i < 4; ++i) out[size_t(i)] = char((value >> (24 - 8 * i)) & 0xFF);
    return out;
}

std::string bigEndianDouble(double value)
{
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    std::string out(8, '\0');
    for (int i = 0; i < 8; ++i) out[size_t(i)] = char((bits >> (56 - 8 * i)) & 0xFF);
    return out;
}

// A dynamic record the way the file writes it: 44 bytes of big-endian header - the flags
// at word 2 and the four inputs' minimums at words 3 to 6, in percent - then one curve
// block per active input: [12, count, 16] and the points as pairs of doubles.
std::string effector(uint32_t flags, const std::vector<int> &minimums,
                     const std::vector<std::vector<std::pair<double, double>>> &blocks)
{
    std::string blob(44, '\0');
    const auto put = [&](size_t at, const std::string &bytes) {
        std::memcpy(&blob[at], bytes.data(), bytes.size());
    };
    put(0, bigEndian32(44));
    put(4, bigEndian32(496));
    put(8, bigEndian32(flags));
    for (size_t i = 0; i < minimums.size() && i < 4; ++i)
        put(12 + 4 * i, bigEndian32(uint32_t(int32_t(minimums[i]))));
    if (!blocks.empty()) put(32, bigEndian32(12 + 16 * uint32_t(blocks.front().size())));
    for (const auto &points : blocks) {
        blob += bigEndian32(12);
        blob += bigEndian32(uint32_t(points.size()));
        blob += bigEndian32(16);
        for (const auto &point : points) {
            blob += bigEndianDouble(point.first);
            blob += bigEndianDouble(point.second);
        }
    }
    return blob;
}

// One tar entry: the 512-byte header with the name and the octal size, the bytes, and
// the padding to the block.
std::string tarEntry(const std::string &name, const std::string &bytes)
{
    std::string header(512, '\0');
    std::memcpy(&header[0], name.data(), std::min<size_t>(name.size(), 99));
    std::snprintf(&header[100], 8, "%07o", 0644);
    std::snprintf(&header[108], 8, "%07o", 0);
    std::snprintf(&header[116], 8, "%07o", 0);
    std::snprintf(&header[124], 12, "%011o", unsigned(bytes.size()));
    std::snprintf(&header[136], 12, "%011o", 0);
    header[156] = '0';
    std::memcpy(&header[257], "ustar", 6);
    std::memset(&header[148], ' ', 8);
    unsigned sum = 0;
    for (unsigned char c : header) sum += c;
    std::snprintf(&header[148], 8, "%06o", sum);
    std::string out = header + bytes;
    out.append((512 - bytes.size() % 512) % 512, '\0');
    return out;
}

bool exec(sqlite3 *db, const std::string &sql)
{
    char *message = nullptr;
    const bool ok = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &message) == SQLITE_OK;
    if (!ok) std::printf("sql failed: %s\n", message != nullptr ? message : "?");
    if (message != nullptr) sqlite3_free(message);
    return ok;
}

bool buildSut(const std::string &path)
{
    std::filesystem::remove(path);
    sqlite3 *db = nullptr;
    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK) return false;
    bool ok = exec(db, "CREATE TABLE Manager (_PW_ID INTEGER, ToolType INTEGER, "
                       "Version INTEGER)");
    ok = ok && exec(db, "INSERT INTO Manager VALUES (1, 0, 139)");
    ok = ok && exec(db, "CREATE TABLE Node (_PW_ID INTEGER, NodeName TEXT, "
                        "NodeVariantID INTEGER, NodeInputOp INTEGER)");
    ok = ok && exec(db, "INSERT INTO Node VALUES (1, 'Sut Test Brush', 42, 12)");
    // Two variants, like the file has: the live one the Node points at, and the one a
    // reset goes back to. The reader has to take the first.
    ok = ok && exec(db, "CREATE TABLE Variant (_PW_ID INTEGER, VariantID INTEGER, "
                        "BrushSize REAL, BrushHardness REAL, Opacity REAL, "
                        "BrushInterval REAL, AntiAlias INTEGER, CompositeMode INTEGER, "
                        "BrushUseIn INTEGER, BrushInLength REAL, BrushInRatio REAL, "
                        "BrushUseOut INTEGER, BrushOutLength REAL, BrushOutRatio REAL, "
                        "BrushSizeEffector BLOB, BrushFlowEffector BLOB, "
                        "BrushFlow REAL, BrushAutoIntervalType INTEGER, "
                        "BrushSizeUnit INTEGER, BrushUseWaterColor INTEGER, "
                        "BrushWaterColor INTEGER, BrushColorMixingMode INTEGER, "
                        "BrushLMSLinearity INTEGER, BrushRotationEffector INTEGER, "
                        "BrushRotationRandomScale REAL, BrushThickness REAL, "
                        "BrushVerticalThicknes INTEGER, BrushAdjustFlowByInterval INTEGER, "
                        "FlickerReduction INTEGER, TextureForPlot INTEGER, "
                        "TextureDensityEffector BLOB, BrushBlendPatternByDarken INTEGER, "
                        "Stickness INTEGER, BrushPatternOrderType INTEGER, "
                        "BrushPatternReverseHorizontal INTEGER, BrushPatternReverseVertical INTEGER, "
                        "BrushRibbon INTEGER, BrushUseSpray INTEGER, BrushSpraySize REAL, "
                        "BrushSprayDensity INTEGER, BrushSprayBias REAL, "
                        "BrushRotationEffectorInSpray INTEGER, BrushRotationRandomInSpray REAL, "
                        "BrushUseWaterEdge INTEGER, BrushWaterEdgeRadius REAL, "
                        "BrushWaterEdgeAlphaPower REAL, BrushWaterEdgeValuePower REAL, "
                        "UseDualBrush INTEGER, DualBrushCompositeMode INTEGER, "
                        "SyncDualBrushSize INTEGER, DualSize REAL, DualFlow REAL, "
                        "DualHardness REAL, DualInterval REAL, BrushAdjustVelocity INTEGER)");
    ok = ok && exec(db, "CREATE TABLE MaterialFile (_PW_ID INTEGER, FileData BLOB)");

    sqlite3_stmt *insert = nullptr;
    ok = ok && sqlite3_prepare_v2(db,
                                  "INSERT INTO Variant VALUES (1, 42, 36.0, 75.0, 80.0, 20.0, "
                                  "3, 2, 1, 20.0, 30.0, 0, 0.0, 0.0, ?, ?, 65, 2, 0, "
                                  "1, 2, 1, 3, 195, 45.0, 58.0, 0, 1, 20, 1, ?, 1, 2, 1, 3, 2, 1, "
                                  "1, 14.0, 7, -50.0, 193, 60.0, 1, 5.0, 35.0, 25.0, 1, 2, 1, 22.0, 80.0, 60.0, 15.0, 0)",
                                  -1, &insert, nullptr) == SQLITE_OK;
    if (insert != nullptr) {
        const std::string size = effector(0x10, {20}, {{{0.0, 0.0}, {0.5, 0.5}, {1.0, 1.0}}});
        // Pressure, tilt, velocity and random: random carries only its header minimum (76%)
        // with no trailing curve block.
        const std::string flow = effector(0xF0, {0, 100, 30, 76},
                                          {{{0.0, 0.0}, {1.0, 1.0}},
                                           {{0.0, 1.0}, {1.0, 0.0}},
                                           {{0.0, 0.0}, {1.0, 0.5}}});
        const std::string density =
            effector(0x10, {24}, {{{0.0, 0.4}, {1.0, 0.3}}});
        sqlite3_bind_blob(insert, 1, size.data(), int(size.size()), SQLITE_TRANSIENT);
        sqlite3_bind_blob(insert, 2, flow.data(), int(flow.size()), SQLITE_TRANSIENT);
        sqlite3_bind_blob(insert, 3, density.data(), int(density.size()), SQLITE_TRANSIENT);
        ok = ok && sqlite3_step(insert) == SQLITE_DONE;
        sqlite3_finalize(insert);
    }
    insert = nullptr;
    ok = ok && sqlite3_prepare_v2(db,
                                  "INSERT INTO Variant VALUES (2, 43, 999.0, 10.0, 10.0, "
                                  "50.0, 0, 0, 0, 0.0, 0.0, 0, 0.0, 0.0, NULL, NULL, 100, 0, 0, "
                                  "0, 0, 0, 0, 0, 0.0, 100.0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, "
                                  "0, 2.0, 5, 0.0, 0, 0.0, 0, 3.0, 20.0, 0.0, 0, 1, 0, 30.0, 100.0, 100.0, 10.0, 1)",
                                  -1, &insert, nullptr) == SQLITE_OK;
    if (insert != nullptr) {
        ok = ok && sqlite3_step(insert) == SQLITE_DONE;
        sqlite3_finalize(insert);
    }

    const std::string xml = "<infolist><version>2.0.0</version><info uuid=\"tip-1\">"
                            "<datalist key=\"systemtag\"><data>Resizable</data>"
                            "<data>BrushPattern</data></datalist></info></infolist>";
    const std::string xml2 = "<infolist><version>2.0.0</version><info uuid=\"tip-2\">"
                             "<datalist key=\"systemtag\"><data>Resizable</data>"
                             "<data>BrushPattern</data></datalist></info></infolist>";
    const std::string png = "\x89PNG\r\n\x1a\n a thumbnail, as far as this reader cares";
    const std::string png2 = "\x89PNG\r\n\x1a\n a second tip thumbnail";
    const std::string tar = tarEntry("icedata/layerData.xml", xml)
                            + tarEntry("thumbnail/thumbnail.png", png)
                            + std::string(1024, '\0');
    const std::string tar2 = tarEntry("icedata/layerData.xml", xml2)
                             + tarEntry("thumbnail/thumbnail.png", png2)
                             + std::string(1024, '\0');
    insert = nullptr;
    ok = ok && sqlite3_prepare_v2(db, "INSERT INTO MaterialFile VALUES (1, ?)", -1, &insert,
                                  nullptr) == SQLITE_OK;
    if (insert != nullptr) {
        sqlite3_bind_blob(insert, 1, tar.data(), int(tar.size()), SQLITE_TRANSIENT);
        ok = ok && sqlite3_step(insert) == SQLITE_DONE;
        sqlite3_finalize(insert);
    }
    insert = nullptr;
    ok = ok && sqlite3_prepare_v2(db, "INSERT INTO MaterialFile VALUES (2, ?)", -1, &insert,
                                  nullptr) == SQLITE_OK;
    if (insert != nullptr) {
        sqlite3_bind_blob(insert, 1, tar2.data(), int(tar2.size()), SQLITE_TRANSIENT);
        ok = ok && sqlite3_step(insert) == SQLITE_DONE;
        sqlite3_finalize(insert);
    }

    sqlite3_close(db);
    return ok;
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    // With a path, this reads that brush and prints what it made of it: a way to look at
    // a real file without the interface.
    if (argc > 1) {
        SutBrush brush;
        std::string error;
        if (!readSutFile(argv[1], brush, error)) {
            std::printf("cannot read: %s\n", error.c_str());
            return 1;
        }
        std::printf("%s: op=%d size=%.2f hardness=%.2f opacity=%.2f spacing=%.2f "
                    "antialias=%d blend=%d\n",
                    brush.name.c_str(), brush.toolOp, brush.size, brush.hardness,
                    brush.opacity, brush.spacing, brush.antialias, brush.compositeMode);
        for (int page = 0; page < int(DynParam::Count); ++page) {
            const DynParam param = DynParam(page);
            if (brush.dynamics.forParam(param).empty()) continue;
            std::printf("   %s:", dynParamKey(param));
            for (const Dynamic &dynamic : brush.dynamics.forParam(param)) {
                std::printf(" %s(", sensorKey(dynamic.sensor));
                for (const CurvePoint &point : dynamic.curve.points())
                    std::printf(" %.3f=%.3f", point.x, point.y);
                std::printf(" )");
            }
            std::printf("\n");
        }
        std::printf("   inOut: type=%d bySpeed=%d in=%d(%.1f/%.1f%%) out=%d(%.1f/%.1f%%) "
                    "size=%d(%.2f) flow=%d(%.2f)\n",
                    brush.inOutType, brush.inOutBySpeed ? 1 : 0,
                    brush.useIn ? 1 : 0, brush.inLength, brush.inRatio,
                    brush.useOut ? 1 : 0, brush.outLength, brush.outRatio,
                    brush.inOutSize ? 1 : 0, brush.inOutSizeMin,
                    brush.inOutFlow ? 1 : 0, brush.inOutFlowMin);
        std::printf("   tip: %dx%d raw, %zu bytes png (count=%zu, order=%d, flip=%d/%d, ribbon=%d)\n",
                    brush.tipImage.width, brush.tipImage.height, brush.tipPng.size(),
                    brush.tipPngs.size(), brush.patternOrder, brush.patternReverseH,
                    brush.patternReverseV, brush.ribbon ? 1 : 0);
        std::printf("   texture: has=%d %dx%d raw, %zu bytes png, forPlot=%d\n",
                    brush.hasTexture ? 1 : 0, brush.textureImage.width, brush.textureImage.height,
                    brush.texturePng.size(), brush.textureForPlot ? 1 : 0);
        return 0;
    }

    const std::string path = (std::filesystem::temp_directory_path() / "prisma_sut_test.sut").string();
    check(buildSut(path), "the fixture is written");
    const std::string png = "\x89PNG\r\n\x1a\n a thumbnail, as far as this reader cares";

    SutBrush brush;
    std::string error;
    const bool read = readSutFile(path, brush, error);
    check(read, std::string("a .sut reads: ") + error);
    if (read) {
        check(brush.name == "Sut Test Brush", "its name comes across");
        check(brush.toolOp == 12, "its kind comes across");
        check(std::abs(brush.size - 36.0f) < 0.01f, "the size is pixels");
        check(std::abs(brush.hardness - 0.75f) < 0.01f
                  && std::abs(brush.opacity - 0.8f) < 0.01f,
              "hardness and opacity come as fractions");
        check(std::abs(brush.spacing - 0.2f) < 0.01f && brush.antialias == 3
                  && brush.compositeMode == 2,
              "spacing, antialias and blend come as they are");
        check(std::abs(brush.flow - 0.65f) < 0.01f,
              "the flow comes as a fraction, apart from the opacity");
        check(brush.intervalType == 2 && brush.sizeUnit == 0,
              "the spacing type and the size unit come across");
        check(brush.useIn && !brush.useOut && std::abs(brush.inLength - 20.0f) < 0.01f,
              "the stroke's in and out come across");
        check(std::abs(brush.size - 999.0f) > 1.0f,
              "the live variant is read, not the reset one");

        const Dynamic *size = brush.dynamics.find(DynParam::Size, Sensor::Pressure);
        check(size != nullptr, "the size is shaped by the pressure");
        if (size != nullptr) {
            const std::vector<CurvePoint> &points = size->curve.points();
            check(points.size() == 3, "with the points the file drew");
            check(points.size() == 3 && std::abs(points[0].y - 0.2f) < 0.01f
                      && std::abs(points[1].y - 0.6f) < 0.01f
                      && std::abs(points[2].y - 1.0f) < 0.01f,
                  "and the minimum the file set already applied");
        }
        const Dynamic *deposit = brush.dynamics.find(DynParam::Opacity, Sensor::Pressure);
        check(deposit != nullptr && deposit->curve.points().size() == 2,
              "the deposit takes the block of every input it names");
        const Dynamic *fast = brush.dynamics.find(DynParam::Opacity, Sensor::Speed);
        check(fast != nullptr && fast->curve.points().size() == 2,
              "and the block after a skipped input is the next input's");
        if (fast != nullptr)
            check(std::abs(fast->curve.points()[1].y - 0.65f) < 0.01f,
                  "with its own minimum applied");
        const Dynamic *randFlow = brush.dynamics.find(DynParam::Opacity, Sensor::Random);
        check(randFlow != nullptr && randFlow->curve.points().size() == 2
                  && std::abs(randFlow->curve.points()[0].y - 0.76f) < 0.01f
                  && std::abs(randFlow->curve.points()[1].y - 1.0f) < 0.01f,
              "random without a curve block uses the header minimum");
        check(brush.dynamics.find(DynParam::Opacity, Sensor::TiltX) == nullptr,
              "the input this program cannot follow is left out");
        check(brush.tipPng.size() == png.size()
                  && std::memcmp(brush.tipPng.data(), png.data(), png.size()) == 0,
              "the pattern material comes back as the tip");
        // The mixture: BrushWaterColor is the mode (2 = Smear), BrushColorMixingMode is
        // only the Standard/Perceptual flag and BrushLMSLinearity the brightness level.
        check(brush.useWaterColor && brush.colorMixingMode == 2 && brush.mixingSpace == 1
                  && brush.lmsLinearity == 3,
              "the watercolor columns come across: mode 2, perceptual, level 3");
        // The tip's spin, the dab's thickness, the stabilizer, the interval-driven flow and
        // the per-dab texture.
        check(brush.rotationEffector == 195 && std::abs(brush.rotationRandomScale - 0.45f) < 0.01f,
              "the rotation flags and the random span come across");
        check(std::abs(brush.thickness - 0.58f) < 0.01f && !brush.thicknessVertical,
              "the thickness comes as a fraction, and which way it squeezes");
        check(brush.adjustFlowByInterval && brush.flickerReduction == 20 && brush.textureForPlot,
              "the interval flow, the stabilizer (>15 preserved) and the per-dab texture come across");
        check(!brush.adjustVelocity, "BrushAdjustVelocity comes across");
        check(std::abs(sutUnitToPixels(2.54f, 1, 96.0f) - 96.0f) < 0.01f &&
                  std::abs(sutUnitToPixels(25.4f, 2, 300.0f) - 300.0f) < 0.01f &&
                  std::abs(sutUnitToPixels(1.0f, 3, 150.0f) - 150.0f) < 0.01f &&
                  std::abs(sutUnitToPixels(6.0f, 4, 96.0f) - 96.0f) < 0.01f &&
                  std::abs(sutUnitToPixels(72.0f, 5, 144.0f) - 144.0f) < 0.01f,
              "unit conversion handles cm, mm, in, pc, and pt");
        check(brush.dynamics.find(DynParam::TextureDepth, Sensor::Pressure) != nullptr,
              "the texture's depth is shaped by the pressure");
        check(brush.blendPatternByDarken && brush.stickness == 2,
              "the darken layering of the tips and the stabilizer's stickness come across");
        const SutMapped wet = sutMapBrush(brush);
        check(wet.brush.colorMixing && wet.brush.colorMixingMode == 2
                  && wet.brush.perceptualMixing,
              "the brush paints smear in the perceptual space");
        check(std::abs(wet.brush.thickness - 0.58f) < 0.01f && wet.brush.textureApplyPerPlot
                  && wet.brush.adjustDensityByGap,
              "the mapped brush carries the thickness, the per-dab texture and the interval flow");
        check(wet.brush.blendTipsByDarken, "and the darken layering of the tips");
        check(brush.tipPngs.size() == 2 && brush.patternOrder == 1 && brush.patternReverseH == 3 &&
                  brush.patternReverseV == 2 && brush.ribbon,
              "multiple BrushPattern tips, repeat order, flip modes, and ribbon come across");
        check(wet.brush.patternOrder == 1 && wet.brush.flipHorizontal == 2 &&
                  wet.brush.flipVertical == 1 && wet.brush.ribbon,
              "mapped brush translates pattern order, flip modes, and ribbon");
        check(brush.useSpray && std::abs(brush.spraySize - 14.0f) < 0.01f &&
                  brush.sprayDensity == 7 && std::abs(brush.sprayBias - (-0.5f)) < 0.01f &&
                  brush.sprayRotationEffector == 193,
              "spray columns come across with normalized bias and rotation flags");
        check(brush.useWaterEdge && std::abs(brush.waterEdgeRadius - 5.0f) < 0.01f &&
                  std::abs(brush.waterEdgeAlphaPower - 0.35f) < 0.01f &&
                  std::abs(brush.waterEdgeValuePower - 0.25f) < 0.01f,
              "watercolor edge columns come across as fractions and pixels");
        check(brush.useDualBrush && brush.dualCompositeMode == 2 && brush.dualSyncSize &&
                  std::abs(brush.dualSize - 22.0f) < 0.01f &&
                  std::abs(brush.dualFlow - 0.8f) < 0.01f,
              "dual brush columns come across with own size and flow");
        check(wet.brush.sprayingEnabled && wet.brush.watercolorEdge &&
                  wet.brush.dualBrushEnabled && std::abs(wet.brush.dualFlow - 0.8f) < 0.01f &&
                  std::abs(wet.brush.sprayDeviation - 0.25f) < 0.01f &&
                  !wet.brush.adjustVelocity,
              "mapped brush carries spray, watercolor edge, dual brush, and adjustVelocity");
    }

    const std::string notABrush = (std::filesystem::temp_directory_path() / "prisma_sut_test.txt").string();
    {
        std::ofstream junk(notABrush, std::ios::binary);
        junk << "this is not a brush\n";
    }
    SutBrush wrong;
    std::string wrongError;
    check(!readSutFile(notABrush, wrong, wrongError) && !wrongError.empty(),
          "a file that is not a brush is refused with a reason");

    // The blend-mode table: every mode the engine has an arithmetic for maps to it, and the
    // ones it does not are named rather than approximated. This is the join between what a
    // .sut stores and what the paint engine can do, so it is checked as a table.
    {
        struct Row {
            SutComposite source;
            BlendMode mode;
        };
        const Row blended[] = {
            {SutComposite::Normal, BlendMode::Normal},
            {SutComposite::Darken, BlendMode::Darken},
            {SutComposite::Multiply, BlendMode::Multiply},
            {SutComposite::ColorBurn, BlendMode::ColorBurn},
            {SutComposite::LinearBurn, BlendMode::LinearBurn},
            {SutComposite::Subtract, BlendMode::Subtract},
            {SutComposite::DarkerColor, BlendMode::DarkerColor},
            {SutComposite::Lighten, BlendMode::Lighten},
            {SutComposite::Screen, BlendMode::Screen},
            {SutComposite::ColorDodge, BlendMode::ColorDodge},
            {SutComposite::Add, BlendMode::LuminosityShineSai},
            {SutComposite::GlowDodge, BlendMode::GlowDodge},
            {SutComposite::AddGlow, BlendMode::AddGlow},
            {SutComposite::BlackBurn, BlendMode::BlackBurn},
            {SutComposite::WhiteBurn, BlendMode::WhiteBurn},
            {SutComposite::CompareDensity, BlendMode::CompareDensity},
            {SutComposite::EraseCompare, BlendMode::EraseCompare},
            {SutComposite::Background, BlendMode::Background},
            {SutComposite::LighterColor, BlendMode::LighterColor},
            {SutComposite::Overlay, BlendMode::Overlay},
            {SutComposite::SoftLight, BlendMode::SoftLight},
            {SutComposite::HardLight, BlendMode::HardLight},
            {SutComposite::VividLight, BlendMode::VividLight},
            {SutComposite::LinearLight, BlendMode::LinearLight},
            {SutComposite::PinLight, BlendMode::PinLight},
            {SutComposite::HardMix, BlendMode::HardMix},
            {SutComposite::Difference, BlendMode::Difference},
            {SutComposite::Exclusion, BlendMode::Exclusion},
            {SutComposite::Hue, BlendMode::Hue},
            {SutComposite::Saturation, BlendMode::Saturation},
            {SutComposite::Color, BlendMode::Color},
            {SutComposite::Brightness, BlendMode::Luminosity},
            {SutComposite::Divide, BlendMode::Divide},
        };
        int wrong = 0;
        for (const Row &row : blended) {
            const SutCompositePlan plan = sutCompositePlan(row.source);
            if (plan.kind != SutCompositePlan::Kind::Blend || plan.mode != row.mode) ++wrong;
        }
        check(wrong == 0, "every mode the engine has maps to its arithmetic");
        check(sutCompositePlan(SutComposite::Erase).kind == SutCompositePlan::Kind::Erase,
              "Erase is a tool that takes alpha, not a blend");
        check(sutCompositePlan(SutComposite::Dissolve).kind == SutCompositePlan::Kind::Unknown,
              "Dissolve is unknown, not merely unsupported");
        check(sutCompositePlan(SutComposite::Through).kind
                  == SutCompositePlan::Kind::Unsupported,
              "a mode the engine lacks says so");

        // And the mapping reaches a brush: the mode, and the erase the tool means.
        SutBrush source;
        source.size = 40.0f;
        source.hardness = 0.5f;
        source.opacity = 0.8f;
        source.flow = 0.25f;
        source.spacing = 0.1f;
        source.antialias = 1;
        source.composite = SutComposite::Multiply;
        const SutMapped mapped = sutMapBrush(source);
        check(mapped.brush.blend == BlendMode::Multiply && !mapped.erase,
              "a Multiply brush arrives as Multiply");
        check(std::abs(mapped.brush.flow - 0.25f) < 1e-6f
                  && std::abs(mapped.brush.opacity - 0.8f) < 1e-6f,
              "with its flow and its opacity kept apart");

        source.toolOp = 12;   // an eraser
        source.composite = SutComposite::Exclusion;
        const SutMapped gum = sutMapBrush(source);
        check(gum.erase, "an eraser erases, whatever mode it stores");

        // The key a preset stores has to come back as the same mode.
        int roundTrip = 0;
        for (int i = 0; i < kBlendModeCount; ++i) {
            BlendMode back = BlendMode::Normal;
            if (!blendModeFromName(blendModeName(BlendMode(i)), back) || back != BlendMode(i))
                ++roundTrip;
        }
        check(roundTrip == 0, "every blend mode round-trips through its key");
        BlendMode unknown = BlendMode::Multiply;
        check(!blendModeFromName("some future mode", unknown) && unknown == BlendMode::Multiply,
              "a key this build does not know leaves the mode alone");
    }

    std::filesystem::remove(path);
    std::filesystem::remove(notABrush);
    std::printf("%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
