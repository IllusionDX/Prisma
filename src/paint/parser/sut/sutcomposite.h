#ifndef PRISMA_PAINT_PARSER_SUT_SUTCOMPOSITE_H
#define PRISMA_PAINT_PARSER_SUT_SUTCOMPOSITE_H

#include "paint/blend.h"

namespace prisma {

// Variant.CompositeMode as Clip Studio writes it. The stored values are not the order
// the panel lists the modes in: the numbering is the one the application keeps, so the
// names follow it one to one (Normal 0, Multiply 2, Exclusion 22, Brightness 26,
// Erase 27, and so on down the enum).
//
// The names are Clip Studio's own labels, byte for byte, so the panel can show them
// unchanged and a label that drifts is a detectable error (sut_audit checks it).
//
// One enum for every tool: an eraser may store any of these, and Node.NodeInputOp is
// what says it is an eraser. The panel hides entries per tool, the numbering does not
// change.
enum class SutComposite : int {
    Normal = 0,
    Darken,
    Multiply,
    ColorBurn,
    LinearBurn,
    Subtract,
    DarkerColor,
    Lighten,
    Screen,
    ColorDodge,
    GlowDodge,
    Add,
    AddGlow,
    LighterColor,
    Overlay,
    SoftLight,
    HardLight,
    VividLight,
    LinearLight,
    PinLight,
    HardMix,
    Difference,
    Exclusion,
    Hue,
    Saturation,
    Color,
    Brightness,
    Erase,
    Dissolve,
    Background,
    Through,
    ReplaceAlpha,
    BlackBurn,
    WhiteBurn,
    CompareDensity,
    EraseCompare,
    Divide,
};

constexpr int kSutCompositeCount = int(SutComposite::Divide) + 1;

inline const char *sutCompositeName(SutComposite mode)
{
    switch (mode) {
    case SutComposite::Normal: return "Normal";
    case SutComposite::Darken: return "Darken";
    case SutComposite::Multiply: return "Multiply";
    case SutComposite::ColorBurn: return "Color burn";
    case SutComposite::LinearBurn: return "Linear burn";
    case SutComposite::Subtract: return "Subtract";
    case SutComposite::DarkerColor: return "Darker color";
    case SutComposite::Lighten: return "Lighten";
    case SutComposite::Screen: return "Screen";
    case SutComposite::ColorDodge: return "Color dodge";
    case SutComposite::GlowDodge: return "Glow dodge";
    case SutComposite::Add: return "Add";
    case SutComposite::AddGlow: return "Add (Glow)";
    case SutComposite::LighterColor: return "Lighter color";
    case SutComposite::Overlay: return "Overlay";
    case SutComposite::SoftLight: return "Soft light";
    case SutComposite::HardLight: return "Hard light";
    case SutComposite::VividLight: return "Vivid light";
    case SutComposite::LinearLight: return "Linear light";
    case SutComposite::PinLight: return "Pin light";
    case SutComposite::HardMix: return "Hard mix";
    case SutComposite::Difference: return "Difference";
    case SutComposite::Exclusion: return "Exclusion";
    case SutComposite::Hue: return "Hue";
    case SutComposite::Saturation: return "Saturation";
    case SutComposite::Color: return "Color";
    case SutComposite::Brightness: return "Brightness";
    case SutComposite::Erase: return "Erase";
    case SutComposite::Dissolve: return "Dissolve";
    case SutComposite::Background: return "Background";
    case SutComposite::Through: return "Through";
    case SutComposite::ReplaceAlpha: return "Replace alpha";
    case SutComposite::BlackBurn: return "Black burn";
    case SutComposite::WhiteBurn: return "White burn";
    case SutComposite::CompareDensity: return "Compare density";
    case SutComposite::EraseCompare: return "Erase (compare)";
    case SutComposite::Divide: return "Divide";
    }
    return "?";
}

// The stored value, or false when the file carries something this reader does not
// know (a newer build may add modes past Divide).
inline bool sutCompositeFromValue(int value, SutComposite &out)
{
    if (value < 0 || value >= kSutCompositeCount) return false;
    out = SutComposite(value);
    return true;
}

// What this program does about one of them.
struct SutCompositePlan {
    enum class Kind {
        Blend,      // the paint engine has this arithmetic
        Erase,      // it removes the backdrop's alpha instead of colouring it
        Unsupported,// no engine for it: the note says what it would take
        Unknown     // what the source itself does with this mode is not established
    };
    Kind kind = Kind::Unsupported;
    BlendMode mode = BlendMode::Normal; // meaningful when kind is Blend
    const char *note = nullptr;
};

// The mapping is deliberately split three ways. Blend means the same arithmetic on the
// same inputs, so the file's intent survives the import; Erase means the mode does not
// colour at all; Unsupported names the formula or the engine feature that is missing,
// so extending the engine stays a mechanical job instead of a new investigation.
inline SutCompositePlan sutCompositePlan(SutComposite mode)
{
    switch (mode) {
    case SutComposite::Normal:
        return {SutCompositePlan::Kind::Blend, BlendMode::Normal, nullptr};
    case SutComposite::Darken:
        return {SutCompositePlan::Kind::Blend, BlendMode::Darken, nullptr};
    case SutComposite::Multiply:
        return {SutCompositePlan::Kind::Blend, BlendMode::Multiply, nullptr};
    case SutComposite::ColorBurn:
        return {SutCompositePlan::Kind::Blend, BlendMode::ColorBurn, nullptr};
    case SutComposite::DarkerColor:
        // The engine has the mode itself: the whole colour of lower luminance, not a
        // per-channel minimum.
        return {SutCompositePlan::Kind::Blend, BlendMode::DarkerColor, nullptr};
    case SutComposite::Lighten:
        return {SutCompositePlan::Kind::Blend, BlendMode::Lighten, nullptr};
    case SutComposite::Screen:
        return {SutCompositePlan::Kind::Blend, BlendMode::Screen, nullptr};
    case SutComposite::ColorDodge:
        return {SutCompositePlan::Kind::Blend, BlendMode::ColorDodge, nullptr};
    case SutComposite::Add:
        // Additive: the engine's additive mode is the same arithmetic, under the name a
        // preset stores for both products' labels.
        return {SutCompositePlan::Kind::Blend, BlendMode::LuminosityShineSai, nullptr};
    case SutComposite::LighterColor:
        return {SutCompositePlan::Kind::Blend, BlendMode::LighterColor, nullptr};
    case SutComposite::Overlay:
        return {SutCompositePlan::Kind::Blend, BlendMode::Overlay, nullptr};
    case SutComposite::SoftLight:
        return {SutCompositePlan::Kind::Blend, BlendMode::SoftLight, nullptr};
    case SutComposite::HardLight:
        return {SutCompositePlan::Kind::Blend, BlendMode::HardLight, nullptr};
    case SutComposite::Difference:
        return {SutCompositePlan::Kind::Blend, BlendMode::Difference, nullptr};
    case SutComposite::Exclusion:
        return {SutCompositePlan::Kind::Blend, BlendMode::Exclusion, nullptr};
    case SutComposite::Hue:
        return {SutCompositePlan::Kind::Blend, BlendMode::Hue, nullptr};
    case SutComposite::Saturation:
        return {SutCompositePlan::Kind::Blend, BlendMode::Saturation, nullptr};
    case SutComposite::Color:
        return {SutCompositePlan::Kind::Blend, BlendMode::Color, nullptr};
    case SutComposite::Brightness:
        // Clip Studio's name for the tonality mode Photoshop calls Luminosity.
        return {SutCompositePlan::Kind::Blend, BlendMode::Luminosity, nullptr};
    case SutComposite::Erase:
        return {SutCompositePlan::Kind::Erase, BlendMode::Normal, nullptr};

    // Separable modes the engine now has: the formulas were ported and verified against
    // the application's own integer chain over every channel pair.
    case SutComposite::LinearBurn:
        return {SutCompositePlan::Kind::Blend, BlendMode::LinearBurn, nullptr};
    case SutComposite::Subtract:
        return {SutCompositePlan::Kind::Blend, BlendMode::Subtract, nullptr};
    case SutComposite::VividLight:
        return {SutCompositePlan::Kind::Blend, BlendMode::VividLight, nullptr};
    case SutComposite::LinearLight:
        return {SutCompositePlan::Kind::Blend, BlendMode::LinearLight, nullptr};
    case SutComposite::PinLight:
        return {SutCompositePlan::Kind::Blend, BlendMode::PinLight, nullptr};
    case SutComposite::HardMix:
        return {SutCompositePlan::Kind::Blend, BlendMode::HardMix, nullptr};
    case SutComposite::Divide:
        return {SutCompositePlan::Kind::Blend, BlendMode::Divide, nullptr};

    // Modes whose arithmetic is not public documentation: they need the code, not the
    // spec (see the algorithm section of the notes).
    case SutComposite::GlowDodge:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "Clip Studio specific: needs the code"};
    case SutComposite::AddGlow:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "Clip Studio specific: add plus a glow amount, needs the code"};
    case SutComposite::BlackBurn:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "Clip Studio specific: needs the code"};
    case SutComposite::WhiteBurn:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "Clip Studio specific: needs the code"};
    case SutComposite::CompareDensity:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "Clip Studio specific: needs the code"};
    case SutComposite::EraseCompare:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "Clip Studio specific: needs the code"};
    case SutComposite::ReplaceAlpha:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "replaces the backdrop's alpha instead of compositing"};
    case SutComposite::Through:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "group pass-through: no layer group has this meaning yet"};
    case SutComposite::Background:
        return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal,
                "paints behind the existing pixels only"};
    case SutComposite::Dissolve:
        // The composer's case for this mode is empty in both channel depths, so what Clip
        // Studio deposits (if anything) is not established; on top of that this engine
        // paints a continuous mask per stroke and a per-pixel random does not fit it.
        return {SutCompositePlan::Kind::Unknown, BlendMode::Normal,
                "empty case in the composer: source behaviour unconfirmed, and no "
                "per-pixel random in the stroke mask"};
    }
    return {SutCompositePlan::Kind::Unsupported, BlendMode::Normal, "unknown mode"};
}

} // namespace prisma

#endif // PRISMA_PAINT_PARSER_SUT_SUTCOMPOSITE_H
