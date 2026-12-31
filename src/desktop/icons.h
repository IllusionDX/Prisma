#pragma once

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace prisma::desktop {

/// Loads and caches Lucide `.svg` icon markup from `assets/icons/` for `prismaui::svg_string`.
class IconLibrary {
public:
    IconLibrary() {
        namespace fs = std::filesystem;
        // Try local ./assets/icons first, then build-time PRISMA_ASSETS_DIR/icons
        if (fs::exists("assets/icons")) {
            base_dir_ = "assets/icons";
        } else {
#ifdef PRISMA_ASSETS_DIR
            fs::path fallback = fs::path(PRISMA_ASSETS_DIR) / "icons";
            if (fs::exists(fallback)) base_dir_ = fallback.string();
#endif
        }
    }

    std::string_view get(std::string_view name) {
        std::string key(name);
        auto it = cache_.find(key);
        if (it != cache_.end()) return it->second;

        std::string content;
        if (!base_dir_.empty()) {
            std::filesystem::path p = std::filesystem::path(base_dir_) / (key + ".svg");
            std::ifstream f(p, std::ios::binary);
            if (f) {
                std::ostringstream ss;
                ss << f.rdbuf();
                content = ss.str();
                // Lucide icons use stroke="currentColor"; normalize to white so PrismaUI `.tint(...)` colors them cleanly
                const std::string needle = "currentColor";
                size_t pos = 0;
                while ((pos = content.find(needle, pos)) != std::string::npos) {
                    content.replace(pos, needle.size(), "#FFFFFF");
                    pos += 7;
                }
            }
        }
        if (content.empty()) {
            content = builtin_svg(key);
        }
        auto [ins, _] = cache_.emplace(std::move(key), std::move(content));
        return ins->second;
    }

private:
    static std::string builtin_svg(std::string_view name) {
        if (name == "select-rect") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M5 3a2 2 0 0 0-2 2"/><path d="M19 3a2 2 0 0 1 2 2"/><path d="M21 19a2 2 0 0 1-2 2"/><path d="M5 21a2 2 0 0 1-2-2"/><path d="M9 3h1"/><path d="M9 21h1"/><path d="M14 3h1"/><path d="M14 21h1"/><path d="M3 9v1"/><path d="M21 9v1"/><path d="M3 14v1"/><path d="M21 14v1"/></svg>)";
        }
        if (name == "select-lasso") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M7 22a5 5 0 0 1-2-4"/><path d="M3.3 14A6.8 6.8 0 0 1 2 10c0-4.4 4.5-8 10-8s10 3.6 10 8-4.5 8-10 8a12 12 0 0 1-5-1"/><path d="M5 18a2 2 0 1 0 0-4 2 2 0 0 0 0 4z"/></svg>)";
        }
        if (name == "magic-wand") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m21.64 3.64-1.28-1.28a1.21 1.21 0 0 0-1.72 0L2.36 18.64a1.21 1.21 0 0 0 0 1.72l1.28 1.28a1.2 1.2 0 0 0 1.72 0L21.64 5.36a1.2 1.2 0 0 0 0-1.72Z"/><path d="m14 7 3 3"/><path d="M5 6v4"/><path d="M19 14v4"/><path d="M10 2v2"/><path d="M7 8H3"/><path d="M21 16h-4"/><path d="M11 3H9"/></svg>)";
        }
        if (name == "gradient") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="3" width="18" height="18" rx="2"/><line x1="7" y1="17" x2="17" y2="7"/><circle cx="7" cy="17" r="1.5" fill="#FFFFFF"/><circle cx="17" cy="7" r="1.5" fill="#FFFFFF"/></svg>)";
        }
        if (name == "liquify") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M2 6c.6.5 1.2 1 2.5 1C7 7 7 5 9.5 5c2.6 0 2.4 2 5 2 2.5 0 2.5-2 5-2 1.3 0 1.9.5 2.5 1"/><path d="M2 12c.6.5 1.2 1 2.5 1 2.5 0 2.5-2 5-2 2.6 0 2.4 2 5 2 2.5 0 2.5-2 5-2 1.3 0 1.9.5 2.5 1"/><path d="M2 18c.6.5 1.2 1 2.5 1 2.5 0 2.5-2 5-2 2.6 0 2.4 2 5 2 2.5 0 2.5-2 5-2 1.3 0 1.9.5 2.5 1"/></svg>)";
        }
        if (name == "magic-fill") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m19 11-8-8-8.6 8.6a2 2 0 0 0 0 2.8l5.2 5.2c.8.8 2 .8 2.8 0L19 11Z"/><path d="m5 2 5 5"/><path d="M2 13h15"/><path d="M20 14v4"/><path d="M18 16h4"/></svg>)";
        }
        if (name == "transform") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="6" y="6" width="12" height="12"/><rect x="3" y="3" width="3" height="3" fill="#FFFFFF"/><rect x="18" y="3" width="3" height="3" fill="#FFFFFF"/><rect x="3" y="18" width="3" height="3" fill="#FFFFFF"/><rect x="18" y="18" width="3" height="3" fill="#FFFFFF"/></svg>)";
        }
        if (name == "flip-h") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M8 3H5a2 2 0 0 0-2 2v14c0 1.1.9 2 2 2h3"/><path d="M16 3h3a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2h-3"/><path d="M12 20v2"/><path d="M12 14v2"/><path d="M12 8v2"/><path d="M12 2v2"/></svg>)";
        }
        if (name == "adjust") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="9"/><path d="M12 3a9 9 0 0 1 0 18z" fill="#FFFFFF"/></svg>)";
        }
        if (name == "folder") {
            return R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M4 20h16a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.93a2 2 0 0 1-1.66-.9l-.82-1.2A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13c0 1.1.9 2 2 2Z"/></svg>)";
        }
        return {};
    }

    std::string base_dir_;
    std::unordered_map<std::string, std::string> cache_;
};

} // namespace prisma::desktop
