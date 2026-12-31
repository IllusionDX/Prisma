#include "paint/xpmcodec.h"

#include "paint/quantize.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace prisma {

namespace {

bool isSpaceChar(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// The C string literals of the file, unescaped: an XPM is C source, so each line of it
// arrives as a quoted string with the escapes C gives them.
std::vector<std::string> quotedStrings(const char *text, size_t len) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < len) {
        if (text[i] != '"') {
            ++i;
            continue;
        }
        ++i;
        std::string value;
        while (i < len && text[i] != '"') {
            char c = text[i++];
            if (c == '\\' && i < len) {
                const char esc = text[i++];
                switch (esc) {
                case 'n': value.push_back('\n'); break;
                case 't': value.push_back('\t'); break;
                case 'r': value.push_back('\r'); break;
                case '0': value.push_back('\0'); break;
                default: value.push_back(esc); break;
                }
            } else {
                value.push_back(c);
            }
        }
        if (i < len) ++i;   // closing quote
        out.push_back(std::move(value));
    }
    return out;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// A color value out of a palette line: the three hex spellings, or a name from the short
// list every XPM author reaches for. `None` is transparency.
bool parseXpmColor(const std::string &value, uint8_t rgba[4], std::string &err) {
    if (value.empty()) {
        err = "an XPM color is empty";
        return false;
    }
    if (value.size() > 1 && value[0] == '#') {
        const std::string hex = value.substr(1);
        auto byte = [&](size_t at, int digits) -> int {
            int v = 0;
            for (int i = 0; i < digits; ++i) v = v * 16 + hexDigit(hex[at + size_t(i)]);
            return v;
        };
        size_t digits = hex.size();
        int r = 0, g = 0, b = 0;
        if (digits == 3) {
            r = hexDigit(hex[0]) * 17;
            g = hexDigit(hex[1]) * 17;
            b = hexDigit(hex[2]) * 17;
        } else if (digits == 6) {
            r = byte(0, 2);
            g = byte(2, 2);
            b = byte(4, 2);
        } else if (digits == 12) {
            // Twelve digits are sixteen bits a channel; the top byte of each is what shows.
            r = byte(0, 1) * 16 + hexDigit(hex[1]);
            g = byte(4, 1) * 16 + hexDigit(hex[5]);
            b = byte(8, 1) * 16 + hexDigit(hex[9]);
        } else {
            err = "an XPM color has an unsupported number of hex digits";
            return false;
        }
        rgba[0] = uint8_t(r);
        rgba[1] = uint8_t(g);
        rgba[2] = uint8_t(b);
        rgba[3] = 255;
        return true;
    }
    std::string lower;
    for (char c : value) lower.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    if (lower == "none") {
        rgba[0] = rgba[1] = rgba[2] = 0;
        rgba[3] = 0;
        return true;
    }
    struct Named { const char *name; uint8_t r, g, b; };
    static const Named names[] = {
        {"black", 0, 0, 0},     {"white", 255, 255, 255}, {"red", 255, 0, 0},
        {"green", 0, 128, 0},   {"lime", 0, 255, 0},      {"blue", 0, 0, 255},
        {"yellow", 255, 255, 0}, {"cyan", 0, 255, 255},    {"aqua", 0, 255, 255},
        {"magenta", 255, 0, 255}, {"fuchsia", 255, 0, 255}, {"gray", 128, 128, 128},
        {"grey", 128, 128, 128}, {"silver", 192, 192, 192}, {"maroon", 128, 0, 0},
        {"olive", 128, 128, 0}, {"purple", 128, 0, 128},   {"teal", 0, 128, 128},
        {"navy", 0, 0, 128},    {"orange", 255, 165, 0},   {"brown", 165, 42, 42},
        {"pink", 255, 192, 203},
    };
    for (const Named &entry : names) {
        if (lower == entry.name) {
            rgba[0] = entry.r;
            rgba[1] = entry.g;
            rgba[2] = entry.b;
            rgba[3] = 255;
            return true;
        }
    }
    err = "an XPM color names a color this reader does not know: " + value;
    return false;
}

} // namespace

bool decodeXpm(const char *text, size_t len, Rgba8Image &out, std::string &err) {
    err.clear();
    if (text == nullptr) {
        err = "not an XPM file";
        return false;
    }
    const std::vector<std::string> strings = quotedStrings(text, len);
    if (strings.empty()) {
        err = "not an XPM file";
        return false;
    }

    int width = 0, height = 0, colorCount = 0, charsPerPixel = 0;
    if (std::sscanf(strings[0].c_str(), "%d %d %d %d", &width, &height, &colorCount, &charsPerPixel) != 4
        || width <= 0 || height <= 0 || colorCount <= 0 || charsPerPixel <= 0 || charsPerPixel > 4) {
        err = "the XPM header is not a size, a palette count and a key width";
        return false;
    }
    if (size_t(colorCount) + 1 > strings.size() || size_t(height) + size_t(colorCount) + 1 > strings.size()) {
        err = "the XPM is cut short";
        return false;
    }

    std::unordered_map<std::string, uint32_t> palette;
    bool anyTransparent = false;
    for (int i = 0; i < colorCount; ++i) {
        const std::string &line = strings[size_t(i) + 1];
        if (int(line.size()) < charsPerPixel) {
            err = "an XPM palette line is cut short";
            return false;
        }
        const std::string key = line.substr(0, size_t(charsPerPixel));
        std::string chosen;
        size_t at = size_t(charsPerPixel);
        while (at < line.size()) {
            while (at < line.size() && isSpaceChar(line[at])) ++at;
            const size_t keyStart = at;
            while (at < line.size() && !isSpaceChar(line[at])) ++at;
            const std::string field = line.substr(keyStart, at - keyStart);
            while (at < line.size() && isSpaceChar(line[at])) ++at;
            const size_t valueStart = at;
            while (at < line.size() && !isSpaceChar(line[at])) ++at;
            const std::string value = line.substr(valueStart, at - valueStart);
            if (field == "c" || (chosen.empty() && (field == "m" || field == "g" || field == "g4" || field == "s")))
                chosen = value;
        }
        if (chosen.empty()) {
            err = "an XPM palette line has no color";
            return false;
        }
        uint8_t rgba[4] = {0, 0, 0, 255};
        if (!parseXpmColor(chosen, rgba, err)) return false;
        if (rgba[3] == 0) anyTransparent = true;
        palette[key] = uint32_t(rgba[0]) | (uint32_t(rgba[1]) << 8) | (uint32_t(rgba[2]) << 16)
                       | (uint32_t(rgba[3]) << 24);
    }

    out = Rgba8Image{};
    out.width = width;
    out.height = height;
    out.alpha = anyTransparent;
    out.samples.assign(size_t(width) * size_t(height) * 4, 0);
    for (int y = 0; y < height; ++y) {
        const std::string &row = strings[size_t(y) + size_t(colorCount) + 1];
        if (int(row.size()) < width * charsPerPixel) {
            err = "an XPM row is cut short";
            return false;
        }
        for (int x = 0; x < width; ++x) {
            const std::string key = row.substr(size_t(x) * size_t(charsPerPixel), size_t(charsPerPixel));
            const auto it = palette.find(key);
            uint8_t *dst = out.samples.data() + (size_t(y) * size_t(width) + size_t(x)) * 4;
            if (it == palette.end()) {
                dst[0] = dst[1] = dst[2] = 0;
                dst[3] = 0;
                anyTransparent = true;
                continue;
            }
            const uint32_t v = it->second;
            dst[0] = uint8_t(v & 0xFFu);
            dst[1] = uint8_t((v >> 8) & 0xFFu);
            dst[2] = uint8_t((v >> 16) & 0xFFu);
            dst[3] = uint8_t((v >> 24) & 0xFFu);
        }
    }
    out.alpha = anyTransparent;
    return true;
}

std::vector<uint8_t> encodeXpm(const Rgba8Image &image, const char *name, std::string &err) {
    err.clear();
    if (image.width <= 0 || image.height <= 0
        || image.samples.size() < size_t(image.width) * size_t(image.height) * 4) {
        err = "the picture is empty";
        return {};
    }

    // The keys are printable ASCII, one or two characters; quote and backslash would need
    // escaping inside the C strings this file is made of, so they are not in the alphabet.
    std::string alphabet;
    for (int c = 33; c < 127; ++c)
        if (c != '"' && c != '\\') alphabet.push_back(char(c));

    // Transparency rides as a key of its own whose color is None; the rest is a palette.
    bool hasTransparency = false;
    std::vector<uint8_t> rgb(size_t(image.width) * size_t(image.height) * 3);
    for (size_t i = 0; i < size_t(image.width) * size_t(image.height); ++i) {
        const uint8_t *p = image.samples.data() + i * 4;
        rgb[i * 3 + 0] = p[0];
        rgb[i * 3 + 1] = p[1];
        rgb[i * 3 + 2] = p[2];
        if (image.alpha && p[3] < 128) hasTransparency = true;
    }
    const IndexedPicture indexed =
        quantizeToPalette(rgb.data(), image.width, image.height, false,
                          hasTransparency ? 255 : 256);
    if (indexed.colorCount <= 0) {
        err = "the palette came back empty";
        return {};
    }

    const int entryCount = indexed.colorCount + (hasTransparency ? 1 : 0);
    const int charsPerPixel = entryCount <= int(alphabet.size()) ? 1 : 2;
    auto keyOf = [&](int entry) -> std::string {
        if (charsPerPixel == 1) return std::string(1, alphabet[size_t(entry)]);
        return std::string(1, alphabet[size_t(entry) / alphabet.size()])
               + alphabet[size_t(entry) % alphabet.size()];
    };

    std::string symbol;
    if (name != nullptr)
        for (const char *c = name; *c != '\0'; ++c)
            symbol.push_back(std::isalnum(static_cast<unsigned char>(*c)) ? *c : '_');
    if (symbol.empty() || std::isdigit(static_cast<unsigned char>(symbol[0]))) symbol = "image_" + symbol;

    const int transparentEntry = hasTransparency ? indexed.colorCount : -1;

    std::string out = "/* XPM */\nstatic char *" + symbol + "[] = {\n";
    out += "\"" + std::to_string(image.width) + " " + std::to_string(image.height) + " "
           + std::to_string(entryCount) + " " + std::to_string(charsPerPixel) + "\",\n";
    for (int i = 0; i < indexed.colorCount; ++i) {
        const uint8_t *c = indexed.colors.data() + size_t(i) * 3;
        char line[64];
        std::snprintf(line, sizeof(line), "#%02X%02X%02X", c[0], c[1], c[2]);
        out += "\"" + keyOf(i) + " c " + line + "\",\n";
    }
    if (hasTransparency) out += "\"" + keyOf(transparentEntry) + " c None\",\n";
    for (int y = 0; y < image.height; ++y) {
        std::string row = "\"";
        for (int x = 0; x < image.width; ++x) {
            const size_t i = size_t(y) * size_t(image.width) + size_t(x);
            const uint8_t *p = image.samples.data() + i * 4;
            if (hasTransparency && image.alpha && p[3] < 128)
                row += keyOf(transparentEntry);
            else
                row += keyOf(indexed.indices[i]);
        }
        row += y + 1 == image.height ? "\"\n" : "\",\n";
        out += row;
    }
    out += "};\n";
    return std::vector<uint8_t>(out.begin(), out.end());
}

} // namespace prisma
