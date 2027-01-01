#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "dialogs/modal_host.h"
#include "dock/dock_workspace.h"
#include "paint/raster/vulkancompositor.h"
#include "panels/panels.h"
#include "app_actions.h"
#include "brush_library.h"
#include "document_io.h"
#include "app_settings.h"
#include "document_session.h"
#include "app_state.h"
#include "app_store.h"

using namespace prisma::desktop;
using Catch::Approx;

namespace {

size_t count_nonzero_alpha(const std::vector<uint8_t>& rgba8) {
    size_t n = 0;
    for (size_t i = 3; i < rgba8.size(); i += 4) {
        if (rgba8[i] > 4u) ++n;
    }
    return n;
}

} // namespace

TEST_CASE("Brush library materials, presets, and offscreen engine previews", "[desktop][brushes]") {
    CHECK(builtin_brush_tips().size() == 7u);
    CHECK(builtin_brush_textures().size() == 6u);
    for (const auto& tip : builtin_brush_tips()) {
        CHECK(!tip.preview_rgba8.empty());
        if (tip.id != "circle") CHECK(tip.mask.valid());
    }
    for (const auto& tex : builtin_brush_textures()) {
        CHECK(!tex.preview_rgba8.empty());
        if (tex.id != "none") CHECK(tex.mask.valid());
    }

    BrushLibrary lib{};
    build_default_brush_library(lib);
    CHECK(lib.folders.size() == 5u);
    CHECK(lib.presets.size() == 16u);

    static constexpr const char* kExpectedIds[] = {
        "pen.gpen", "pen.mapping", "pen.turnip",
        "pencil.classic", "pencil.darker", "pencil.rough",
        "brush.soft", "brush.marker", "brush.round", "watercolor.wash",
        "airbrush.soft", "airbrush.hard", "airbrush.spray",
        "eraser.hard", "eraser.soft", "eraser.kneaded"
    };
    for (const char* id : kExpectedIds) {
        CHECK(lib.find_preset_index(id) >= 0);
    }
    CHECK(lib.find_preset_index("fill.bucket") < 0);
    CHECK(lib.find_folder_index("airbrush") >= 0);
    CHECK(lib.find_folder_index("fill") < 0);

    // Authentic offscreen C++ engine S-curve banner & TipDab rasterization
    const int rough_idx = lib.find_preset_index("pencil.rough");
    REQUIRE(rough_idx >= 0);
    BrushPreset rough = lib.presets[static_cast<size_t>(rough_idx)];
    const uint64_t h0 = rough.preview_hash();

    std::vector<uint8_t> banner_rgba;
    render_engine_stroke_preview_rgba8(rough, 0xFF181A18u, 0xFF5DA07Eu, 440, 68, banner_rgba);
    CHECK(banner_rgba.size() == 440u * 68u * 4u);
    CHECK(count_nonzero_alpha(banner_rgba) > 180u);

    std::vector<uint8_t> dab_rgba;
    render_engine_tip_dab_rgba8(rough, 120, 96, dab_rgba);
    CHECK(dab_rgba.size() == 120u * 96u * 4u);
    CHECK(count_nonzero_alpha(dab_rgba) > 60u);

    rough.dual_brush_enabled = true;
    rough.dual_tip_id = "soft-star";
    resolve_preset_materials(rough);
    CHECK(rough.preview_hash() != h0);

    std::vector<uint8_t> dual_rgba;
    render_engine_stroke_preview_rgba8(rough, 0xFF181A18u, 0xFF5DA07Eu, 220, 48, dual_rgba);
    CHECK(count_nonzero_alpha(dual_rgba) > 80u);
}

TEST_CASE("Brush library JSON and sidecar persistence round-trip", "[desktop][brushes][io]") {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "prisma_desktop_test_brushes";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir, ec);

    BrushLibrary lib{};
    build_default_brush_library(lib);

    const int gp_idx = lib.find_preset_index("pen.gpen");
    REQUIRE(gp_idx >= 0);
    auto& gp = lib.presets[static_cast<size_t>(gp_idx)];
    gp.size_px = 37.0f;
    gp.favorite = true;
    gp.shortcut_key = "1";
    gp.visibility.flow = true;
    gp.visibility.scatter = true;
    gp.visibility.min_size = true;

    // Custom brush with custom procedural/sidecar tip & texture
    BrushPreset custom = gp;
    custom.id = lib.make_unique_preset_id("custom");
    custom.name = "Bristle Sidecar Test";
    custom.is_builtin = false;
    custom.folder_id.clear();
    custom.tip_id = "custom:" + custom.id;
    custom.tip.width = 12;
    custom.tip.height = 12;
    custom.tip.alpha.assign(144u, 210u);
    custom.texture_id = "custom:" + custom.id;
    custom.texture.width = 16;
    custom.texture.height = 16;
    custom.texture.level.assign(256u, 128u);
    custom.texture_depth = 0.5f;
    custom.dual_brush_enabled = true;
    custom.dual_brush_mode = 2;
    custom.spraying_enabled = true;
    custom.particle_density = 7;
    lib.presets.push_back(custom);
    lib.active_preset_id = custom.id;
    lib.folders[0].shortcut_key = "shift-1";

    const fs::path json_file = tmp_dir / "brush-library.json";
    REQUIRE(save_brush_library(lib, json_file));
    REQUIRE(fs::exists(json_file));

    BrushLibrary reloaded{};
    REQUIRE(load_brush_library(reloaded, json_file));
    CHECK(reloaded.active_preset_id == custom.id);
    CHECK(reloaded.folders[0].shortcut_key == "shift-1");

    const int rgp_idx = reloaded.find_preset_index("pen.gpen");
    REQUIRE(rgp_idx >= 0);
    auto& rgp = reloaded.presets[static_cast<size_t>(rgp_idx)];
    CHECK(rgp.size_px == Approx(37.0f).margin(1e-3f));
    CHECK(rgp.favorite);
    CHECK(rgp.shortcut_key == "1");
    CHECK(rgp.visibility.flow);
    CHECK(rgp.visibility.scatter);
    CHECK(rgp.visibility.min_size);

    // Factory reset preserves favorite/shortcut while restoring default size & visibility
    REQUIRE(reset_preset_to_factory(rgp));
    CHECK(rgp.size_px == Approx(24.0f).margin(1e-3f));
    CHECK(rgp.favorite);
    CHECK(rgp.shortcut_key == "1");
    CHECK(!rgp.visibility.scatter);

    const int rcus_idx = reloaded.find_preset_index(custom.id);
    REQUIRE(rcus_idx >= 0);
    const auto& rcus = reloaded.presets[static_cast<size_t>(rcus_idx)];
    CHECK(rcus.dual_brush_enabled);
    CHECK(rcus.dual_brush_mode == 2);
    CHECK(rcus.spraying_enabled);

    // SQLite store round-trip: deduplicated binary assets, extra_tips ordering, and orphan pruning
    {
        const fs::path db_file = tmp_dir / "prisma.db";
        std::error_code db_ec;
        fs::remove(db_file, db_ec);

        BrushLibrary db_lib{};
        build_default_brush_library(db_lib);

        BrushPreset b1{};
        b1.id = "custom_db_1";
        b1.name = "DB Multi Tip 1";
        b1.is_builtin = false;
        b1.tip_id = "custom:custom_db_1";
        b1.tip.width = 8;
        b1.tip.height = 8;
        b1.tip.alpha.assign(64u, 200u);
        prisma::TipMask et1, et2;
        et1.width = 8; et1.height = 8; et1.alpha.assign(64u, 110u);
        et2.width = 8; et2.height = 8; et2.alpha.assign(64u, 55u);
        b1.extra_tips = {et1, et2};
        b1.texture_id = "custom:shared_tex";
        b1.texture.width = 16;
        b1.texture.height = 16;
        b1.texture.level.assign(256u, 90u);
        b1.texture_depth = 0.7f;
        b1.pattern_order = 1;
        b1.ribbon = true;
        db_lib.presets.push_back(b1);

        // Second brush shares the exact same texture -> must deduplicate to 1 asset row
        BrushPreset b2 = b1;
        b2.id = "custom_db_2";
        b2.name = "DB Multi Tip 2";
        b2.extra_tips.clear();
        db_lib.presets.push_back(b2);
        db_lib.active_preset_id = b1.id;

        REQUIRE(save_brush_library(db_lib, db_file));
        REQUIRE(fs::exists(db_file));
        // 3 distinct tips (200, 110, 55) + 1 shared texture (90) = 4 assets total
        CHECK(count_store_assets(db_file) == 4);

        BrushLibrary db_loaded{};
        REQUIRE(load_brush_library(db_loaded, db_file));
        CHECK(db_loaded.active_preset_id == b1.id);
        const int i1 = db_loaded.find_preset_index(b1.id);
        REQUIRE(i1 >= 0);
        const auto& rb1 = db_loaded.presets[static_cast<size_t>(i1)];
        CHECK(rb1.tip.valid());
        CHECK(rb1.tip.alpha[0] == 200u);
        REQUIRE(rb1.extra_tips.size() == 2);
        CHECK(rb1.extra_tips[0].alpha[0] == 110u);
        CHECK(rb1.extra_tips[1].alpha[0] == 55u);
        CHECK(rb1.texture.valid());
        CHECK(rb1.texture.level[0] == 90u);
        CHECK(rb1.pattern_order == 1);
        CHECK(rb1.ribbon);

        // Deleting b1 prunes its unique extra tips (2 assets) while preserving shared tip & texture
        db_loaded.presets.erase(db_loaded.presets.begin() + i1);
        REQUIRE(save_brush_library(db_loaded, db_file));
        CHECK(count_store_assets(db_file) == 2);

        // Settings key/value round-trip inside the same prisma.db
        nlohmann::json s_in = {{"dark_theme", false}, {"ui_scale", 1.25f}, {"enable_wintab", true}};
        REQUIRE(save_settings_json_db(s_in, db_file));
        nlohmann::json s_out;
        REQUIRE(load_settings_json_db(s_out, db_file));
        CHECK(s_out["dark_theme"] == false);
        CHECK(s_out["ui_scale"].get<float>() == Approx(1.25f));
        CHECK(s_out["enable_wintab"] == true);

        // Portable .ptl pack export/import with deduplicated SHA-256 assets
        const fs::path ptl_pack = tmp_dir / "pack.ptl";
        fs::remove(ptl_pack, db_ec);
        BrushFolder pack_folder{};
        pack_folder.id = "custom_pack";
        pack_folder.name = "My Pack";
        BrushPreset p1 = b1;
        p1.folder_id = pack_folder.id;
        BrushPreset p2 = b2;
        p2.folder_id = pack_folder.id;
        PtlMetadata meta{};
        meta.pack_name = "Studio Test Pack";
        meta.author = "Tester";
        meta.license = "CC0-1.0";
        REQUIRE(export_brushes_ptl({pack_folder}, {p1, p2}, ptl_pack, meta));
        CHECK(count_store_assets(ptl_pack) == 4);

        PtlLoadResult loaded_ptl{};
        REQUIRE(load_ptl(ptl_pack, loaded_ptl));
        CHECK(loaded_ptl.meta.format == "prisma-brush-pack");
        CHECK(loaded_ptl.meta.pack_name == "Studio Test Pack");
        CHECK(loaded_ptl.meta.author == "Tester");
        CHECK(loaded_ptl.meta.license == "CC0-1.0");
        CHECK(loaded_ptl.warnings.empty());
        REQUIRE(loaded_ptl.folders.size() == 1);
        REQUIRE(loaded_ptl.presets.size() == 2);
        CHECK(loaded_ptl.presets[0].engine_id == "prisma.classic");
        CHECK(loaded_ptl.presets[0].extra_tips.size() == 2);

        BrushLibrary imported_lib{};
        build_default_brush_library(imported_lib);
        PtlLoadResult import_rep{};
        REQUIRE(import_ptl_into_library(ptl_pack, imported_lib, &import_rep));
        CHECK(imported_lib.find_folder_index("custom_pack") >= 0);
        // Importing the same pack again must assign unique IDs instead of overwriting
        const size_t before_reimport = imported_lib.presets.size();
        REQUIRE(import_ptl_into_library(ptl_pack, imported_lib));
        CHECK(imported_lib.presets.size() == before_reimport + 2);

        // Future engine + unknown fields + extensions must survive save/reload without data loss
        BrushPreset future{};
        future.id = "future_oil_1";
        future.name = "Thick Oil Test";
        future.engine_id = "prisma.oil";
        future.engine_version = 2;
        future.size_px = 32.0f;
        future.opacity = 0.65f;
        future.hardness = 0.4f;
        future.flow = 0.5f;
        future.spacing = 0.12f;
        future.preserved_extra_json = nlohmann::json{
            {"root", {{"futureTag", "v2"}}},
            {"common", {{"customCommon", 7}}},
            {"foreign_params", {{"wetness", 0.85}, {"bristleCount", 64}}},
            {"fallback", {{"size", 28.0}, {"opacity", 0.55}, {"hardness", 0.35},
                          {"flow", 0.45}, {"spacing", 0.15}}},
            {"extensions", {{"vendor.demo", {{"enabled", true}}}}}
        }.dump();
        const fs::path future_ptl = tmp_dir / "future_oil.ptl";
        REQUIRE(export_brush_ptl(future, future_ptl));

        PtlLoadResult future_res{};
        REQUIRE(load_ptl(future_ptl, future_res));
        REQUIRE(future_res.presets.size() == 1);
        CHECK(!future_res.warnings.empty()); // warns about unsupported engine prisma.oil
        const auto& rf = future_res.presets[0];
        CHECK(rf.engine_id == "prisma.oil");
        CHECK(rf.engine_version == 2);
        CHECK(rf.size_px == Approx(28.0f)); // applied fallback
        CHECK(rf.opacity == Approx(0.55f));
        CHECK(rf.hardness == Approx(0.35f));
        CHECK(rf.flow == Approx(0.45f));
        CHECK(rf.spacing == Approx(0.15f));
        const nlohmann::json extra_back = nlohmann::json::parse(rf.preserved_extra_json);
        CHECK(extra_back["foreign_params"]["wetness"].get<double>() == Approx(0.85));
        CHECK(extra_back["foreign_params"]["bristleCount"].get<int>() == 64);
        CHECK(extra_back["extensions"]["vendor.demo"]["enabled"] == true);
        CHECK(extra_back["root"]["futureTag"] == "v2");
        CHECK(extra_back["common"]["customCommon"].get<int>() == 7);

        // Re-saving inside prisma.db must keep the unrecognized engine's payload intact
        BrushLibrary fut_lib{};
        build_default_brush_library(fut_lib);
        fut_lib.presets.push_back(rf);
        const fs::path fut_db = tmp_dir / "future_roundtrip.db";
        REQUIRE(save_brush_library_db(fut_lib, fut_db));
        BrushLibrary fut_lib2{};
        REQUIRE(load_brush_library_db(fut_lib2, fut_db));
        const int fi = fut_lib2.find_preset_index("future_oil_1");
        REQUIRE(fi >= 0);
        CHECK(fut_lib2.presets[static_cast<size_t>(fi)].engine_id == "prisma.oil");
        const nlohmann::json extra_db =
            nlohmann::json::parse(fut_lib2.presets[static_cast<size_t>(fi)].preserved_extra_json);
        CHECK(extra_db["foreign_params"]["bristleCount"].get<int>() == 64);
    }
    CHECK(rcus.particle_density == 7);
#ifdef PRISMA_HAVE_PNG
    CHECK(rcus.tip.valid());
    CHECK(rcus.tip.width == 12);
    CHECK(rcus.tip.height == 12);
    CHECK(rcus.tip.alpha[0] == 210u);
    CHECK(rcus.texture.valid());
    CHECK(rcus.texture.width == 16);
    CHECK(rcus.texture.height == 16);
#endif

    fs::remove_all(tmp_dir, ec);
}

TEST_CASE("Viewport camera affine bijection and rotation pivot invariance", "[desktop][camera]") {
    DocumentTab tab{};
    tab.init_blank(800, 600);
    const prismaui::Size vp{1200.0f, 900.0f};

    static constexpr float kAngles[] = {0.0f, 33.5f, -45.0f, 90.0f, 142.0f, -180.0f};
    static constexpr float kZooms[] = {0.35f, 1.0f, 3.25f};

    for (float ang : kAngles) {
        for (float z : kZooms) {
            for (int flip_mask = 0; flip_mask < 4; ++flip_mask) {
                tab.zoom = z;
                tab.pan = {184.0f, 92.0f};
                tab.view_rotation_deg = ang;
                tab.view_flipped_h = (flip_mask & 1) != 0;
                tab.view_flipped_v = (flip_mask & 2) != 0;

                const prismaui::Vec2 doc_pt{237.5f, 419.25f};
                const prismaui::Vec2 scr_pt = tab.doc_to_screen_local(doc_pt);
                const prismaui::Vec2 back_pt = tab.screen_local_to_doc(scr_pt);
                CHECK(back_pt.x == Approx(doc_pt.x).margin(1e-2f));
                CHECK(back_pt.y == Approx(doc_pt.y).margin(1e-2f));
            }
        }
    }

    // Pivot invariance during viewport center rotation
    tab.last_viewport_size = vp;
    tab.view_rotation_deg = 0.0f;
    tab.view_flipped_h = false;
    tab.view_flipped_v = false;
    tab.fit_to_viewport();
    const prismaui::Vec2 center_scr{vp.width * 0.5f, vp.height * 0.5f};
    const prismaui::Vec2 center_doc_before = tab.screen_local_to_doc(center_scr);
    tab.rotate_view_around_center(47.0f);
    const prismaui::Vec2 center_doc_after = tab.screen_local_to_doc(center_scr);
    CHECK(center_doc_before.x == Approx(center_doc_after.x).margin(1e-2f));
    CHECK(center_doc_before.y == Approx(center_doc_after.y).margin(1e-2f));
}

TEST_CASE("Folder hierarchy, 16F multi-depth document I/O, and shortcut overrides", "[desktop][io][shortcuts]") {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "prisma_desktop_test_io";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir, ec);

    std::unordered_map<std::string, std::string> overrides{{"tool::magic_fill", "alt-m"}};
    CHECK(resolve_action_chord("tool::magic_fill", overrides) == "alt-m");
    CHECK(format_chord_label("shift-w") == "Shift+W");

    // 16F multi-layer document with nested folder hierarchy -> .prisma round-trip
    DocumentTab tab{};
    tab.id = 1;
    tab.title = "DepthFolderTest";
    const prisma::PixelFormat fmt16f{prisma::ColorMode::RGB, prisma::ChannelDepth::Half};
    tab.init_blank(64, 64, 300.0, 0xFFFFFFFFu, fmt16f);

    prisma::Layer& folder_ly = tab.doc.addFolder("Ink Group", 1);
    const auto folder_id = folder_ly.id;
    prisma::Layer& child = tab.doc.addLayer("Lineart", 1);
    child.parentId = folder_id;
    const uint8_t red_px[4] = {220, 40, 50, 255};
    write_rgba8_to_layer(child, 10, 10, 1, 1, red_px, 4);
    tab.doc.markAllDirty();

    ExportOptionsConfig eo{};
    const fs::path prisma_file = tmp_dir / "nested_16f.prisma";
    REQUIRE(export_document_file(tab, prisma_file.string(), eo));
    auto reopened_prisma = open_document_file(2, prisma_file.string());
    REQUIRE(reopened_prisma != nullptr);
    CHECK(reopened_prisma->doc.pixelFormat().depth == prisma::ChannelDepth::Half);

    // PSD folder hierarchy round-trip
    DocumentTab psd_tab{};
    psd_tab.id = 3;
    psd_tab.init_blank(64, 64, 300.0, 0xFFFFFFFFu, prisma::PixelFormat{});
    prisma::Layer& pf_ly = psd_tab.doc.addFolder("Characters", 1);
    const auto pf_id = pf_ly.id;
    prisma::Layer& pchild = psd_tab.doc.addLayer("Hero", 1);
    pchild.parentId = pf_id;
    write_rgba8_to_layer(pchild, 8, 8, 1, 1, red_px, 4);
    psd_tab.doc.markAllDirty();

    const fs::path psd_file = tmp_dir / "nested_folders.psd";
    REQUIRE(export_document_file(psd_tab, psd_file.string(), eo));
    auto reopened_psd = open_document_file(4, psd_file.string());
    REQUIRE(reopened_psd != nullptr);

    bool found_folder = false;
    bool found_nested_child = false;
    decltype(pf_ly.id) reopened_folder_id = 0;
    for (const auto& ly : reopened_psd->doc.layers()) {
        if (ly.isFolder() && ly.name == "Characters") {
            found_folder = true;
            reopened_folder_id = ly.id;
        }
    }
    for (const auto& ly : reopened_psd->doc.layers()) {
        if (!ly.isFolder() && ly.name == "Hero" && reopened_folder_id != 0 && ly.parentId == reopened_folder_id) {
            found_nested_child = true;
        }
    }
    CHECK(found_folder);
    CHECK(found_nested_child);

    fs::remove_all(tmp_dir, ec);
}

TEST_CASE("Stylus pressure dynamics modulate painted dab area even with default linear curve", "[desktop][pressure][regression]") {
    auto count_painted_pixels = [](bool pressure_size, float pressure) -> size_t {
        StudioAppState st{};
        build_default_brush_library(st.brush_lib);
        st.select_preset(st.brush_lib.find_preset_index("pen.gpen"));

        auto& bp = st.current_preset();
        bp.size_px = 40.0f;
        bp.hardness = 1.0f;
        bp.opacity = 1.0f;
        bp.flow = 1.0f;
        bp.pressure_size = pressure_size;
        bp.pressure_opacity = false;
        bp.pressure_size_min = 0.05f;
        bp.pressure_size_curve = prisma::Curve{}; // Default linear identity curve!

        DocumentTab tab{};
        tab.init_blank(128, 128, 300.0, 0x00000000u);
        st.sync_painter_from_preset(tab.painter);

        tab.painter.begin(tab.doc, 64.0f, 64.0f, pressure, 0xFF102030u, false, 0.0f);
        tab.painter.end();

        size_t nonzero = 0;
        prisma::Document::ViewportTileUploadFn cb =
            [](void* ud, int, int, int tw, int th, const uint8_t* data, int pitch) {
                auto* count = static_cast<size_t*>(ud);
                for (int r = 0; r < th; ++r) {
                    const uint8_t* row = data + r * pitch;
                    for (int c = 0; c < tw; ++c) {
                        if (row[c * 4 + 3] > 4u) ++(*count);
                    }
                }
            };
        tab.doc.markAllDirty();
        tab.doc.consumeViewportDirtyTilesPremulRgba8(true, cb, &nonzero);
        return nonzero;
    };

    const size_t px_light = count_painted_pixels(true, 0.15f);
    const size_t px_full  = count_painted_pixels(true, 1.00f);
    REQUIRE(px_light > 0u);
    REQUIRE(px_full > 400u);
    CHECK(px_light * 3u < px_full);

    // Disabling pressure_size must produce the exact same dab footprint regardless of pressure
    const size_t px_const_light = count_painted_pixels(false, 0.15f);
    const size_t px_const_full  = count_painted_pixels(false, 1.00f);
    CHECK(px_const_light == px_const_full);
}

TEST_CASE("Canvas viewport pan drag (Space+drag, middle mouse, Hand tool) and Space key release",
          "[desktop][canvas][pan][regression]") {
    StudioAppState st{};
    build_default_brush_library(st.brush_lib);
    st.select_preset(st.brush_lib.find_preset_index("pen.gpen"));
    st.create_new_document(400, 300);
    DocumentTab* cur = st.current_tab();
    REQUIRE(cur != nullptr);

    prismaui::WindowOptions wopts{};
    wopts.width = 640;
    wopts.height = 480;
    wopts.visible = false;
    wopts.backend = prismaui::PreferredBackend::Software;

    prismaui::UiSurface surf;
    if (!surf.create_standalone(wopts, [&](prismaui::Window& w) -> prismaui::ElementPtr {
            if (!st.canvas_focus.valid()) {
                st.canvas_focus = w.create_focus_handle();
                st.canvas_focus.focus(w);
            }
            const auto pal = st.dark_theme ? widgets::StudioPalette::obsidian()
                                           : widgets::StudioPalette::light();
            return prismaui::div()
                .size_full()
                .track_focus(st.canvas_focus)
                .on_key_capture([&st](prismaui::KeyEvent& ev, prismaui::Window&) {
                    if (ev.key_code == prismaui::key::Space && !ev.mods.ctrl && !ev.mods.alt) {
                        st.space_held = ev.pressed;
                    } else if ((ev.key_code == 'R' || ev.key_code == 'r') && !ev.mods.ctrl && !ev.mods.alt) {
                        st.r_held = ev.pressed;
                    }
                })
                .child(panels::build_canvas_column(st, st.current_tab(), pal, w))
                .into_any();
        })) {
        SUCCEED("Headless platform window unavailable on this host");
        return;
    }

    surf.render_frame();
    cur->pan = {100.0f, 80.0f};

    auto make_mouse_ptr = [](prismaui::PointerAction action, prismaui::MouseButton btn,
                             prismaui::Vec2 pos, uint32_t mask) {
        prismaui::PointerEvent ev{};
        ev.pointer_id = 0;
        ev.pointer_type = prismaui::PointerType::Mouse;
        ev.action = action;
        ev.button = btn;
        ev.buttons_mask = mask;
        ev.is_primary = true;
        ev.sample.position = pos;
        ev.coalesced.push_back(ev.sample);
        return ev;
    };

    SECTION("Space hold + left drag pans canvas and releasing Space clears space_held") {
        surf.dispatch_key_event(prismaui::KeyEvent{prismaui::key::Space, true, {}, false});
        REQUIRE(st.space_held);

        const prismaui::Vec2 start_pan = cur->pan;
        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Down, prismaui::MouseButton::Left, {200.0f, 200.0f},
            prismaui::pointer_buttons::Left));
        CHECK(st.panning);

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Move, prismaui::MouseButton::Left, {265.0f, 240.0f},
            prismaui::pointer_buttons::Left));
        CHECK(cur->pan.x == Approx(start_pan.x + 65.0f).margin(0.5f));
        CHECK(cur->pan.y == Approx(start_pan.y + 40.0f).margin(0.5f));

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Up, prismaui::MouseButton::Left, {265.0f, 240.0f}, 0u));
        CHECK(!st.panning);

        // Regression check: key-release MUST reach on_key_capture so Space does not get stuck!
        surf.dispatch_key_event(prismaui::KeyEvent{prismaui::key::Space, false, {}, false});
        CHECK(!st.space_held);
    }

    SECTION("Middle-mouse drag pans canvas even when Brush tool is active") {
        st.tool = ActiveTool::Brush;
        st.space_held = false;
        const prismaui::Vec2 start_pan = cur->pan;

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Down, prismaui::MouseButton::Middle, {180.0f, 180.0f},
            prismaui::pointer_buttons::Middle));
        CHECK(st.panning);

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Move, prismaui::MouseButton::Middle, {150.0f, 230.0f},
            prismaui::pointer_buttons::Middle));
        CHECK(cur->pan.x == Approx(start_pan.x - 30.0f).margin(0.5f));
        CHECK(cur->pan.y == Approx(start_pan.y + 50.0f).margin(0.5f));

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Up, prismaui::MouseButton::Middle, {150.0f, 230.0f}, 0u));
        CHECK(!st.panning);
    }

    SECTION("Hand tool left drag pans canvas without Space") {
        st.tool = ActiveTool::Hand;
        st.space_held = false;
        const prismaui::Vec2 start_pan = cur->pan;

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Down, prismaui::MouseButton::Left, {220.0f, 210.0f},
            prismaui::pointer_buttons::Left));
        CHECK(st.panning);

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Move, prismaui::MouseButton::Left, {270.0f, 190.0f},
            prismaui::pointer_buttons::Left));
        CHECK(cur->pan.x == Approx(start_pan.x + 50.0f).margin(0.5f));
        CHECK(cur->pan.y == Approx(start_pan.y - 20.0f).margin(0.5f));

        surf.dispatch_pointer_event(make_mouse_ptr(
            prismaui::PointerAction::Up, prismaui::MouseButton::Left, {270.0f, 190.0f}, 0u));
        CHECK(!st.panning);
    }

    SECTION("Closing the last document tab leaves app open with empty workspace state") {
        REQUIRE(st.tabs.size() == 1u);
        st.request_close_tab(0, surf.window()->gpu());
        CHECK(st.tabs.empty());
        CHECK(st.active_tab == -1);
        CHECK(st.current_tab() == nullptr);
        // Rendering empty workspace must not crash
        surf.render_frame();
    }
}

namespace {

// Intentionally overwrites stack memory after a frame builder returns to catch any
// dangling stack references captured by UI button lambdas (e.g. ModalActions).
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
int clobber_stack_frame(int seed) {
    volatile uint8_t buf[2048];
    int acc = seed;
    for (size_t i = 0; i < sizeof(buf); ++i) {
        buf[i] = static_cast<uint8_t>((i * 37u + static_cast<size_t>(seed)) & 0xFFu);
        acc ^= buf[i];
    }
    return acc;
}

prismaui::Rect find_hitbox_bounds(prismaui::Element& root, prismaui::Window& win,
                                  prismaui::Size vp, uint64_t id) {
    prismaui::LayoutTree layout;
    prismaui::LayoutContext lcx{layout, nullptr, 1.0f};
    auto rid = root.request_layout(prismaui::kInvalidLayoutNode, lcx);
    layout.compute(rid, vp);
    prismaui::HitboxRegistry hb;
    prismaui::DeferredOverlayQueue deferred_q;
    prismaui::PrepaintContext pcx{layout, hb, {-100.0f, -100.0f}, 0, 0, false,
                                  {0.0f, 0.0f, vp.width, vp.height}};
    pcx.deferred_queue = &deferred_q;
    pcx.viewport_rect = {0.0f, 0.0f, vp.width, vp.height};
    root.prepaint(layout.bounds(rid), win, pcx);
    pcx.flush_deferred(win);
    if (const prismaui::Hitbox* h = hb.find_by_id(id)) {
        return h->bounds;
    }
    return {};
}

prismaui::CursorKind find_hitbox_cursor(prismaui::Element& root, prismaui::Window& win,
                                        prismaui::Size vp, uint64_t id) {
    prismaui::LayoutTree layout;
    prismaui::LayoutContext lcx{layout, nullptr, 1.0f};
    auto rid = root.request_layout(prismaui::kInvalidLayoutNode, lcx);
    layout.compute(rid, vp);
    prismaui::HitboxRegistry hb;
    prismaui::DeferredOverlayQueue deferred_q;
    prismaui::PrepaintContext pcx{layout, hb, {-100.0f, -100.0f}, 0, 0, false,
                                  {0.0f, 0.0f, vp.width, vp.height}};
    pcx.deferred_queue = &deferred_q;
    pcx.viewport_rect = {0.0f, 0.0f, vp.width, vp.height};
    root.prepaint(layout.bounds(rid), win, pcx);
    pcx.flush_deferred(win);
    if (const prismaui::Hitbox* h = hb.find_by_id(id)) {
        return h->cursor;
    }
    return prismaui::CursorKind::Default;
}

} // namespace

TEST_CASE("Canvas cursor switches cleanly between Hidden (brush), Hand (Space), and ZoomIn/ZoomOut (Ctrl+Space)",
          "[desktop][canvas][cursor][regression]") {
    StudioAppState st{};
    build_default_brush_library(st.brush_lib);
    st.select_preset(st.brush_lib.find_preset_index("pen.gpen"));
    st.create_new_document(400, 300);

    prismaui::WindowOptions wopts{};
    wopts.width = 640;
    wopts.height = 480;
    wopts.visible = false;
    wopts.backend = prismaui::PreferredBackend::Software;
    prismaui::UiSurface surf;
    if (!surf.create_standalone(wopts, [](prismaui::Window&) -> prismaui::ElementPtr {
            return prismaui::div().size_full().into_any();
        })) {
        SUCCEED("Headless platform window unavailable on this host");
        return;
    }

    const auto pal = widgets::StudioPalette::obsidian();
    constexpr uint64_t kIdCanvas = prismaui::element_id("prisma::canvas");
    auto probe_cursor = [&]() {
        auto el = panels::build_canvas_column(st, st.current_tab(), pal, *surf.window());
        return find_hitbox_cursor(*el, *surf.window(), {640.0f, 480.0f}, kIdCanvas);
    };

    // 1. Brush tool hides OS cursor so no crosshair overlays the brush ring
    st.tool = ActiveTool::Brush;
    st.space_held = false;
    st.ctrl_held = false;
    st.scrub_zooming = false;
    CHECK(probe_cursor() == prismaui::CursorKind::Hidden);

    // 2. Holding Space shows only Hand cursor
    st.space_held = true;
    CHECK(probe_cursor() == prismaui::CursorKind::Hand);

    // 3. Holding Ctrl+Space shows native ZoomIn cursor; dragging outward switches to ZoomOut
    st.ctrl_held = true;
    CHECK(probe_cursor() == prismaui::CursorKind::ZoomIn);
    st.scrub_zooming = true;
    st.scrub_zoom_out = true;
    CHECK(probe_cursor() == prismaui::CursorKind::ZoomOut);

    // 4. Holding Alt alone temporarily hides the OS cursor while the pipette overlay renders
    st.space_held = false;
    st.ctrl_held = false;
    st.scrub_zooming = false;
    st.alt_held = true;
    CHECK(probe_cursor() == prismaui::CursorKind::Hidden);
    CHECK(st.tool == ActiveTool::Brush);
    st.alt_held = false;
    CHECK(probe_cursor() == prismaui::CursorKind::Hidden);
}

TEST_CASE("UnsavedChanges Don't Save callback survives ModalActions stack lifetime (no use-after-return)",
          "[desktop][modal][memory][regression]") {
    StudioAppState st{};
    build_default_brush_library(st.brush_lib);
    st.create_new_document(200, 200);
    st.dialogs.active = StudioModalKind::UnsavedChanges;
    st.dialogs.pending_close_tab = 0;
    st.dialogs.pending_close_title = "Untitled 1";
    st.dialogs.quit_after_close_sequence = true;

    int confirm_calls = 0;
    int confirm_idx = -1;
    bool confirm_save = true;
    const auto pal = widgets::StudioPalette::obsidian();

    prismaui::WindowOptions wopts{};
    wopts.width = 800;
    wopts.height = 600;
    wopts.visible = false;
    wopts.backend = prismaui::PreferredBackend::Software;

    prismaui::UiSurface surf;
    if (!surf.create_standalone(wopts, [&](prismaui::Window& w) -> prismaui::ElementPtr {
            // Stack-local ModalActions that is destroyed as soon as this lambda returns!
            dialogs::ModalActions local_acts{
                .on_confirm_close_tab = [&st, &w, &confirm_calls, &confirm_idx, &confirm_save](int idx, bool save_first) {
                    ++confirm_calls;
                    confirm_idx = idx;
                    confirm_save = save_first;
                    st.allow_immediate_quit = true;
                    w.quit();
                }
            };
            auto root = prismaui::div().size_full();
            if (auto modal = dialogs::build_active_modal(st, st.current_tab(), pal, w, local_acts)) {
                root.child(std::move(modal));
            }
            return std::move(root).into_any();
        })) {
        SUCCEED("Headless platform window unavailable on this host");
        return;
    }

    surf.render_frame();
    // Overwrite stack memory where local_acts lived during render_frame()
    volatile int clobber = clobber_stack_frame(42);
    (void)clobber;

    // Locate exact center of the "Don't Save" button and click it through UiSurface
    dialogs::ModalActions probe_acts{};
    auto probe_root = prismaui::div().size_full();
    probe_root.child(dialogs::build_active_modal(st, st.current_tab(), pal, *surf.window(), probe_acts));
    const prismaui::Rect btn_rc = find_hitbox_bounds(
        probe_root, *surf.window(), {800.0f, 600.0f}, prismaui::element_id("uns-nosave"));
    REQUIRE(btn_rc.w > 10.0f);
    REQUIRE(btn_rc.h > 10.0f);

    const prismaui::Vec2 click_pt{btn_rc.x + btn_rc.w * 0.5f, btn_rc.y + btn_rc.h * 0.5f};
    auto make_click = [](prismaui::PointerAction act, prismaui::Vec2 pos, uint32_t mask) {
        prismaui::PointerEvent ev{};
        ev.pointer_id = 0;
        ev.pointer_type = prismaui::PointerType::Mouse;
        ev.action = act;
        ev.button = prismaui::MouseButton::Left;
        ev.buttons_mask = mask;
        ev.is_primary = true;
        ev.sample.position = pos;
        ev.coalesced.push_back(ev.sample);
        return ev;
    };

    surf.dispatch_pointer_event(make_click(prismaui::PointerAction::Down, click_pt, prismaui::pointer_buttons::Left));
    surf.dispatch_pointer_event(make_click(prismaui::PointerAction::Up, click_pt, 0u));

    CHECK(confirm_calls == 1);
    CHECK(confirm_idx == 0);
    CHECK(!confirm_save);
    CHECK(st.allow_immediate_quit);
    CHECK(!surf.needs_redraw());
    surf.pump_events();
    CHECK(!surf.is_open());
}

TEST_CASE("SubToolDetail dialog is draggable via header and live scratchpad paints real pixels",
          "[desktop][brush_editor][regression]") {
    StudioAppState st{};
    build_default_brush_library(st.brush_lib);
    st.select_preset(st.brush_lib.find_preset_index("pen.gpen"));
    st.create_new_document(400, 300);
    st.dialogs.active = StudioModalKind::SubToolDetail;
    const auto pal = widgets::StudioPalette::obsidian();

    prismaui::WindowOptions wopts{};
    wopts.width = 1100;
    wopts.height = 800;
    wopts.visible = false;
    wopts.backend = prismaui::PreferredBackend::Software;

    prismaui::UiSurface surf;
    if (!surf.create_standalone(wopts, [&](prismaui::Window& w) -> prismaui::ElementPtr {
            dialogs::ModalActions acts{};
            auto root = prismaui::div().size_full();
            if (auto modal = dialogs::build_active_modal(st, st.current_tab(), pal, w, acts)) {
                root.child(std::move(modal));
            }
            return std::move(root).into_any();
        })) {
        SUCCEED("Headless platform window unavailable on this host");
        return;
    }

    surf.render_frame();
    const float init_x = st.dialogs.modal_x;
    const float init_y = st.dialogs.modal_y;

    auto make_ptr = [](prismaui::PointerAction act, prismaui::Vec2 pos, uint32_t mask) {
        prismaui::PointerEvent ev{};
        ev.pointer_id = 0;
        ev.pointer_type = prismaui::PointerType::Mouse;
        ev.action = act;
        ev.button = prismaui::MouseButton::Left;
        ev.buttons_mask = mask;
        ev.is_primary = true;
        ev.sample.position = pos;
        ev.coalesced.push_back(ev.sample);
        return ev;
    };

    // 1. Drag modal header by (+60, +35) DIPs
    const prismaui::Vec2 hdr_pt{init_x + 80.0f, init_y + 16.0f};
    surf.dispatch_pointer_event(make_ptr(prismaui::PointerAction::Down, hdr_pt, prismaui::pointer_buttons::Left));
    CHECK(st.dialogs.modal_dragging);
    surf.dispatch_pointer_event(make_ptr(prismaui::PointerAction::Move, {hdr_pt.x + 60.0f, hdr_pt.y + 35.0f}, prismaui::pointer_buttons::Left));
    surf.dispatch_pointer_event(make_ptr(prismaui::PointerAction::Up, {hdr_pt.x + 60.0f, hdr_pt.y + 35.0f}, 0u));
    CHECK(!st.dialogs.modal_dragging);
    CHECK(st.dialogs.modal_x == Approx(init_x + 60.0f).margin(1.0f));
    CHECK(st.dialogs.modal_y == Approx(init_y + 35.0f).margin(1.0f));

    // Re-render at dragged position and locate scratchpad canvas hitbox
    surf.render_frame();
    dialogs::ModalActions probe_acts{};
    auto probe_root = prismaui::div().size_full();
    probe_root.child(dialogs::build_active_modal(st, st.current_tab(), pal, *surf.window(), probe_acts));
    const prismaui::Rect pad_rc = find_hitbox_bounds(
        probe_root, *surf.window(), {1100.0f, 800.0f}, prismaui::element_id("brush-scratchpad-canvas"));
    REQUIRE(pad_rc.w > 100.0f);
    REQUIRE(pad_rc.h > 60.0f);

    // 2. Paint a live stroke on the scratchpad and verify real pixels land in scratchpad.doc
    const prismaui::Vec2 p0{pad_rc.x + 40.0f, pad_rc.y + pad_rc.h * 0.5f};
    const prismaui::Vec2 p1{pad_rc.x + 140.0f, pad_rc.y + pad_rc.h * 0.5f};
    surf.dispatch_pointer_event(make_ptr(prismaui::PointerAction::Down, p0, prismaui::pointer_buttons::Left));
    surf.dispatch_pointer_event(make_ptr(prismaui::PointerAction::Move, p1, prismaui::pointer_buttons::Left));
    surf.dispatch_pointer_event(make_ptr(prismaui::PointerAction::Up, p1, 0u));

    size_t painted_px = 0;
    prisma::Document::ViewportTileUploadFn cb =
        [](void* ud, int, int, int tw, int th, const uint8_t* data, int pitch) {
            auto* cnt = static_cast<size_t*>(ud);
            for (int r = 0; r < th; ++r) {
                const uint8_t* row = data + r * pitch;
                for (int c = 0; c < tw; ++c) {
                    if (row[c * 4 + 3] > 4u) ++(*cnt);
                }
            }
        };
    st.dialogs.scratchpad.doc.markAllDirty();
    st.dialogs.scratchpad.doc.consumeViewportDirtyTilesPremulRgba8(true, cb, &painted_px);
    CHECK(painted_px > 100u);
}

TEST_CASE("DockLayoutModel splits, tab merges, floating palettes, natural restore, and JSON round-trip",
          "[desktop][dock]") {
    using namespace prisma::desktop::dock;
    DockLayoutModel model;

    // Default layout holds main canvas as fill and all 6 studio panels docked
    REQUIRE(model.root() != nullptr);
    CHECK(model.holds_main_surface(model.root().get()));
    for (const auto& id : model.toggleable_panel_ids()) {
        CHECK(model.is_docked(id));
        CHECK(model.is_visible(id));
    }

    // 1. Center drop merges BrushSize into Color as a tabbed group
    REQUIRE(model.dock_panel(panel_id::kBrushSize, panel_id::kColor, DockDropRelation::Center));
    const DockNode* color_grp = model.find_group_of(panel_id::kColor);
    REQUIRE(color_grp != nullptr);
    REQUIRE(color_grp->panels.size() == 2u);
    CHECK(color_grp->active_panel_id() == panel_id::kBrushSize);

    REQUIRE(model.activate_panel(panel_id::kColor));
    CHECK(model.find_group_of(panel_id::kColor)->active_panel_id() == panel_id::kColor);

    // 2. Main canvas refuses Center tab merge
    CHECK(!model.dock_panel(panel_id::kLayers, panel_id::kCanvas, DockDropRelation::Center));

    // 3. Outer-edge left dock keeps ToolStrip pinned at index 0
    REQUIRE(model.dock_panel(panel_id::kNavigator, "", DockDropRelation::Left));
    REQUIRE(model.root()->kind == DockNode::Kind::Split);
    REQUIRE(model.root()->children.size() >= 2u);
    CHECK(model.root()->children[0]->active_panel_id() == panel_id::kToolStrip);
    CHECK(model.root()->children[1]->active_panel_id() == panel_id::kNavigator);

    // 4. Float -> Move -> Resize -> Close -> Show restores via natural placement
    REQUIRE(model.float_panel(panel_id::kLayers, 140.0f, 95.0f, 280.0f, 360.0f));
    CHECK(model.is_floating(panel_id::kLayers));
    CHECK(!model.is_docked(panel_id::kLayers));
    REQUIRE(model.move_floating(panel_id::kLayers, 210.0f, 130.0f));
    REQUIRE(model.resize_floating(panel_id::kLayers, 310.0f, 400.0f));
    REQUIRE(model.floating_panels().size() == 1u);
    CHECK(model.floating_panels()[0].x == Approx(210.0f));
    CHECK(model.floating_panels()[0].width == Approx(310.0f));

    // 5. JSON persistence round-trip preserves tabbed groups and floating panels
    const nlohmann::json saved = model.to_json();
    DockLayoutModel restored;
    REQUIRE(restored.from_json(saved));
    CHECK(restored.is_floating(panel_id::kLayers));
    REQUIRE(restored.floating_panels().size() == 1u);
    CHECK(restored.floating_panels()[0].width == Approx(310.0f));
    REQUIRE(restored.find_group_of(panel_id::kColor) != nullptr);
    CHECK(restored.find_group_of(panel_id::kColor)->panels.size() == 2u);

    // 6. Closing and toggling re-docks Layers cleanly
    REQUIRE(restored.close_panel(panel_id::kLayers));
    CHECK(!restored.is_visible(panel_id::kLayers));
    REQUIRE(restored.toggle_panel(panel_id::kLayers));
    CHECK(restored.is_docked(panel_id::kLayers));

    // 7. Reset restores canonical 3-column default layout with 0 floating panels
    restored.reset_default();
    CHECK(restored.floating_panels().empty());
    CHECK(restored.find_group_of(panel_id::kColor)->panels.size() == 1u);
}

TEST_CASE("Dock drop-zone hit-testing resolves Center, directional splits, outer edges, and canvas edge-only rules",
          "[desktop][dock]") {
    using namespace prisma::desktop::dock;
    DockInteractionState ui{};
    ui.workspace_rect = {0.0f, 32.0f, 1400.0f, 840.0f};
    ui.group_rects[panel_id::kCanvas] = {294.0f, 32.0f, 838.0f, 840.0f};
    ui.group_dockable[panel_id::kCanvas] = false;
    ui.group_rects[panel_id::kLayers] = {1132.0f, 460.0f, 268.0f, 412.0f};
    ui.group_dockable[panel_id::kLayers] = true;

    // Outer right edge -> full-height Right surround
    auto r_outer = resolve_dock_drop_target(ui, panel_id::kColor, {1395.0f, 200.0f});
    CHECK(r_outer.anchor_id.empty());
    CHECK(r_outer.relation == DockDropRelation::Right);

    // Center of dockable Layers panel -> Center tab merge
    auto r_tab = resolve_dock_drop_target(ui, panel_id::kColor, {1260.0f, 660.0f});
    CHECK(r_tab.anchor_id == panel_id::kLayers);
    CHECK(r_tab.relation == DockDropRelation::Center);

    // Top edge of Layers panel -> Top split
    auto r_top = resolve_dock_drop_target(ui, panel_id::kColor, {1260.0f, 480.0f});
    CHECK(r_top.anchor_id == panel_id::kLayers);
    CHECK(r_top.relation == DockDropRelation::Top);

    // Center of main Canvas refuses drop (so panels never tab-merge onto the canvas!)
    auto r_canvas_mid = resolve_dock_drop_target(ui, panel_id::kColor, {700.0f, 450.0f});
    CHECK(r_canvas_mid.relation == DockDropRelation::None);

    // Left edge of main Canvas accepts Left dock
    auto r_canvas_left = resolve_dock_drop_target(ui, panel_id::kColor, {320.0f, 450.0f});
    CHECK(r_canvas_left.anchor_id == panel_id::kCanvas);
    CHECK(r_canvas_left.relation == DockDropRelation::Left);
}

TEST_CASE("StudioPalette obsidian uses neutral carbon gray and obsidian-purple accent", "[desktop][theme]") {
    const auto pal = widgets::StudioPalette::obsidian();
    // Neutral carbon chrome/panel/canvas: green must NOT dominate red or blue (no greenish cast)
    CHECK(pal.bg_canvas.g <= pal.bg_canvas.b);
    CHECK(pal.bg_panel.g <= pal.bg_panel.b);
    CHECK(pal.bg_chrome.g <= pal.bg_chrome.b);
    // Obsidian-purple accent & selection: blue > red > green
    CHECK(pal.accent.b > pal.accent.r);
    CHECK(pal.accent.r > pal.accent.g);
    CHECK(pal.bg_selected.b > pal.bg_selected.g);
}

TEST_CASE("Layer visibility toggle compositing accuracy and 1080p performance", "[desktop][layers][perf]") {
    DocumentTab tab{};
    tab.init_blank(1920, 1080, 300.0, 0xFFFFFFFFu);

    // Add two extra layers with partial strokes & translucent color
    prisma::Layer& l1 = tab.doc.layers()[1];
    std::vector<uint8_t> red_block(16u * 16u * 4u);
    for (size_t i = 0; i < 16u * 16u; ++i) {
        red_block[i * 4 + 0] = 200u; red_block[i * 4 + 1] = 40u;
        red_block[i * 4 + 2] = 60u;  red_block[i * 4 + 3] = 128u;
    }
    write_rgba8_to_layer(l1, 50, 50, 16, 16, red_block.data(), 4);
    prisma::Layer& l2 = tab.doc.addLayer("Ink", 2);
    std::vector<uint8_t> blue_block(4u * 4u * 4u);
    for (size_t i = 0; i < 4u * 4u; ++i) {
        blue_block[i * 4 + 0] = 30u; blue_block[i * 4 + 1] = 80u;
        blue_block[i * 4 + 2] = 220u; blue_block[i * 4 + 3] = 255u;
    }
    write_rgba8_to_layer(l2, 54, 54, 4, 4, blue_block.data(), 4);

    prismaui::WindowOptions wopts{};
    wopts.width = 160;
    wopts.height = 120;
    wopts.visible = false;
    wopts.backend = prismaui::PreferredBackend::Software;
    prismaui::UiSurface surf;
    REQUIRE(surf.create_standalone(wopts, [](prismaui::Window&) -> prismaui::ElementPtr {
        return prismaui::div().size_full().into_any();
    }));

    // Warm up full upload
    tab.sync_gpu_texture(surf.window()->gpu());

    // Verify composited pixels before hiding Paper:
    // (10, 10) = white paper; (51, 51) = 50% red over white; (55, 55) = solid blue over red over white
    auto host_px = [&](int x, int y) {
        const size_t idx = (static_cast<size_t>(y) * 1920u + static_cast<size_t>(x)) * 4u;
        return std::array<uint8_t, 4>{
            tab.host_premul_rgba8[idx + 0], tab.host_premul_rgba8[idx + 1],
            tab.host_premul_rgba8[idx + 2], tab.host_premul_rgba8[idx + 3]};
    };
    CHECK(host_px(10, 10) == std::array<uint8_t, 4>{255, 255, 255, 255});
    CHECK(host_px(55, 55) == std::array<uint8_t, 4>{30, 80, 220, 255});
    CHECK(host_px(51, 51)[0] > 215u); // Blended red over white
    CHECK(host_px(51, 51)[3] == 255u);

    // Measure hiding + showing full-canvas Paper layer (135 tiles)
    const auto t0 = std::chrono::steady_clock::now();
    tab.doc.setLayerVisible(0, false);
    tab.sync_gpu_texture(surf.window()->gpu());
    CHECK(host_px(10, 10) == std::array<uint8_t, 4>{0, 0, 0, 0});
    CHECK(host_px(55, 55) == std::array<uint8_t, 4>{30, 80, 220, 255});
    CHECK(host_px(51, 51)[3] == 128u);

    tab.doc.setLayerVisible(0, true);
    tab.sync_gpu_texture(surf.window()->gpu());
    const auto t1 = std::chrono::steady_clock::now();
    CHECK(host_px(10, 10) == std::array<uint8_t, 4>{255, 255, 255, 255});
    CHECK(host_px(55, 55) == std::array<uint8_t, 4>{30, 80, 220, 255});

    const double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    INFO("Hide + show full 1080p Paper layer took " << elapsed_ms << " ms");
    CHECK(elapsed_ms < 80.0);
}

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>

TEST_CASE("D3D11 GPU layer compositor parity and 4K zero-upload toggle performance", "[desktop][gpu][perf]") {
    prismaui::WindowOptions wopts{};
    wopts.width = 256;
    wopts.height = 192;
    wopts.visible = false;
    wopts.backend = prismaui::PreferredBackend::D3D11;

    prismaui::UiSurface surf;
    if (!surf.create_standalone(wopts, [](prismaui::Window&) -> prismaui::ElementPtr {
            return prismaui::div().size_full().into_any();
        })) {
        SUCCEED("D3D11 unavailable on this runner; skipping GPU compositor test");
        return;
    }
    auto& gpu = surf.window()->gpu();
    if (gpu.backend_kind() != prismaui::GpuBackendKind::D3D11) {
        SUCCEED("Surface fell back to non-D3D11 backend; skipping GPU compositor test");
        return;
    }

    auto readback_d3d11_rgba8 = [&](prismaui::TextureHandle tex, std::vector<uint8_t>& out) -> bool {
        auto* dev = static_cast<ID3D11Device*>(gpu.native_device());
        auto* ctx = static_cast<ID3D11DeviceContext*>(gpu.native_context());
        auto* src = static_cast<ID3D11Texture2D*>(gpu.native_texture_resource(tex));
        if (!dev || !ctx || !src) return false;
        D3D11_TEXTURE2D_DESC td{};
        src->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        td.MiscFlags = 0;
        ID3D11Texture2D* stg = nullptr;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &stg)) || !stg) return false;
        ctx->CopyResource(stg, src);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        bool ok = false;
        if (SUCCEEDED(ctx->Map(stg, 0, D3D11_MAP_READ, 0, &mapped))) {
            out.resize(static_cast<size_t>(td.Width) * static_cast<size_t>(td.Height) * 4u);
            for (UINT y = 0; y < td.Height; ++y) {
                std::memcpy(out.data() + static_cast<size_t>(y) * td.Width * 4u,
                            static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                            static_cast<size_t>(td.Width) * 4u);
            }
            ctx->Unmap(stg, 0);
            ok = true;
        }
        stg->Release();
        return ok;
    };

    // 1) Pixel parity across Normal, Multiply, Overlay, Clipped, Folder, Mask, and Correction
    {
        DocumentTab tab{};
        tab.init_blank(192, 128, 300.0, 0xFFEEE8DCu); // Warm off-white paper

        // Layer 1: translucent warm red (Normal)
        std::vector<uint8_t> block(64u * 64u * 4u);
        for (size_t i = 0; i < 64u * 64u; ++i) {
            block[i * 4 + 0] = 210u; block[i * 4 + 1] = 70u; block[i * 4 + 2] = 60u; block[i * 4 + 3] = 180u;
        }
        write_rgba8_to_layer(tab.doc.layers()[1], 16, 16, 64, 64, block.data(), 4);

        // Layer 2: Multiply cyan-blue clipped to Layer 1
        prisma::Layer& mulL = tab.doc.addLayer("MultiplyClip", 2);
        std::vector<uint8_t> mulBlk(80u * 80u * 4u);
        for (size_t i = 0; i < 80u * 80u; ++i) {
            mulBlk[i * 4 + 0] = 80u; mulBlk[i * 4 + 1] = 170u; mulBlk[i * 4 + 2] = 230u; mulBlk[i * 4 + 3] = 200u;
        }
        write_rgba8_to_layer(mulL, 24, 24, 80, 80, mulBlk.data(), 4);
        tab.doc.setLayerBlend(2, prisma::BlendMode::Multiply);
        tab.doc.setLayerClipped(2, true);
        tab.doc.setLayerOpacity(2, 0.85f);

        // Layer 3: Overlay gold with layer mask (hideAll + partial reveal)
        prisma::Layer& ovL = tab.doc.addLayer("OverlayMasked", 3);
        std::vector<uint8_t> ovBlk(96u * 64u * 4u);
        for (size_t i = 0; i < 96u * 64u; ++i) {
            ovBlk[i * 4 + 0] = 240u; ovBlk[i * 4 + 1] = 200u; ovBlk[i * 4 + 2] = 50u; ovBlk[i * 4 + 3] = 220u;
        }
        write_rgba8_to_layer(ovL, 40, 32, 96, 64, ovBlk.data(), 4);
        tab.doc.setLayerBlend(3, prisma::BlendMode::Overlay);
        tab.doc.createLayerMask(3, true);
        if (auto* mg = std::get_if<prisma::TileGrid<1, uint8_t>>(&tab.doc.layers()[3].mask.data())) {
            for (int y = 40; y < 80; ++y)
                for (int x = 50; x < 110; ++x)
                    mg->setPixel(x, y, 200u);
        }
        tab.doc.markAllDirty();

        // GPU composite
        tab.sync_gpu_texture(gpu);
        REQUIRE(tab.last_sync_used_gpu_compositor);
        std::vector<uint8_t> gpuPx;
        REQUIRE(readback_d3d11_rgba8(tab.gpu_tex, gpuPx));

        // CPU reference composite (premultiplied RGBA8)
        tab.doc.ensureHostComposite();
        int maxDiff = 0;
        for (int y = 0; y < 128; ++y) {
            for (int x = 0; x < 192; ++x) {
                const uint32_t c = tab.doc.compositePixel8(x, y);
                const uint32_t a = (c >> 24) & 0xFFu;
                const int cr = static_cast<int>(((c & 0xFFu) * a + 127u) / 255u);
                const int cg = static_cast<int>((((c >> 8) & 0xFFu) * a + 127u) / 255u);
                const int cb = static_cast<int>((((c >> 16) & 0xFFu) * a + 127u) / 255u);
                const size_t off = (static_cast<size_t>(y) * 192u + static_cast<size_t>(x)) * 4u;
                maxDiff = std::max(maxDiff, std::abs(cr - static_cast<int>(gpuPx[off + 0])));
                maxDiff = std::max(maxDiff, std::abs(cg - static_cast<int>(gpuPx[off + 1])));
                maxDiff = std::max(maxDiff, std::abs(cb - static_cast<int>(gpuPx[off + 2])));
                maxDiff = std::max(maxDiff, std::abs(static_cast<int>(a) - static_cast<int>(gpuPx[off + 3])));
            }
        }
        INFO("Max channel diff between D3D11 GPU compositor and CPU reference: " << maxDiff);
        CHECK(maxDiff <= 2);

        // Single-tile eyedropper matches GPU pixel without full host recomposite
        const uint32_t picked = tab.doc.sampleCompositePixel8(60, 50);
        CHECK((picked >> 24) == 255u);

        tab.destroy_gpu(gpu);
    }

    // 1b) Regression: painting with VulkanCompute (or Avx2) raster backend while UI runs on D3D11
    // must persist committed strokes in D3D11 VRAM after pen-up (never vanish on dropPreview!).
    for (prisma::RasterBackendKind rb : {prisma::RasterBackendKind::Avx2, prisma::RasterBackendKind::VulkanCompute}) {
        DocumentTab tab{};
        tab.init_blank(256, 256, 300.0, 0xFFFFFFFFu);
        tab.painter.setRasterBackend(rb);
        tab.painter.brush.size = 24.0f;
        tab.painter.brush.opacity = 1.0f;
        tab.painter.brush.flow = 1.0f;
        tab.painter.brush.hardness = 1.0f;

        // Initial blank sync (Paper white)
        tab.sync_gpu_texture(gpu);
        REQUIRE(tab.last_sync_used_gpu_compositor);

        // Paint an opaque red stroke across (40,128) -> (200,128)
        tab.painter.begin(tab.doc, 40.0f, 128.0f, 1.0f, 0xFF0000FFu, false, 0.0f);
        tab.painter.beginBatch();
        tab.painter.move(120.0f, 128.0f, 1.0f, 8.0f);
        tab.painter.move(200.0f, 128.0f, 1.0f, 16.0f);
        tab.painter.flushBatch();
        // Mid-stroke preview sync
        tab.sync_gpu_texture(gpu);
        // Pen-up commit + dropPreview
        tab.painter.end();
        tab.sync_gpu_texture(gpu);

        std::vector<uint8_t> gpuPx;
        REQUIRE(readback_d3d11_rgba8(tab.gpu_tex, gpuPx));
        const size_t midOff = (128u * 256u + 120u) * 4u;
        // Center of committed red stroke over white Paper must be red (R > 220, G < 40, B < 40, A == 255)
        CHECK(gpuPx[midOff + 0] > 220u);
        CHECK(gpuPx[midOff + 1] < 40u);
        CHECK(gpuPx[midOff + 2] < 40u);
        CHECK(gpuPx[midOff + 3] == 255u);

        tab.destroy_gpu(gpu);
    }

    // 2) 4K (3840x2160) 8-layer zero-upload visibility toggle & opacity drag benchmark
    {
        DocumentTab tab{};
        tab.init_blank(3840, 2160, 300.0, 0xFFFFFFFFu);

        // Populate 6 extra layers with blend modes & sparse artwork across the 4K canvas
        std::vector<uint8_t> strokeBlk(128u * 128u * 4u);
        for (size_t i = 0; i < 128u * 128u; ++i) {
            strokeBlk[i * 4 + 0] = 180u; strokeBlk[i * 4 + 1] = 90u;
            strokeBlk[i * 4 + 2] = 220u; strokeBlk[i * 4 + 3] = 160u;
        }
        const prisma::BlendMode modes[6] = {
            prisma::BlendMode::Normal, prisma::BlendMode::Multiply, prisma::BlendMode::Overlay,
            prisma::BlendMode::SoftLight, prisma::BlendMode::Screen, prisma::BlendMode::LuminosityShineSai
        };
        for (int li = 0; li < 6; ++li) {
            prisma::Layer& nl = tab.doc.addLayer("Art " + std::to_string(li));
            write_rgba8_to_layer(nl, 200 + li * 400, 150 + li * 200, 128, 128, strokeBlk.data(), 4);
            tab.doc.setLayerBlend(tab.doc.count() - 1, modes[li]);
        }
        tab.doc.markAllDirty();

        // Warm-up initial VRAM population
        tab.sync_gpu_texture(gpu);
        REQUIRE(tab.last_sync_used_gpu_compositor);

        // Flush GPU queue before measuring toggle
        auto* ctx = static_cast<ID3D11DeviceContext*>(gpu.native_context());
        const auto t0 = std::chrono::steady_clock::now();
        tab.doc.setLayerVisible(0, false);
        tab.sync_gpu_texture(gpu);
        const uint64_t upHide = tab.d3d11_gpu.last_uploaded_color_tiles();

        tab.doc.setLayerVisible(0, true);
        tab.sync_gpu_texture(gpu);
        const uint64_t upShow = tab.d3d11_gpu.last_uploaded_color_tiles();
        ctx->Flush();
        const auto t1 = std::chrono::steady_clock::now();

        const double toggle_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        CHECK(upHide == 0u);
        CHECK(upShow == 0u);
        INFO("4K 8-layer D3D11 GPU hide + show Paper (2040x2 tiles): " << toggle_ms << " ms (uploaded tiles: " << upHide << "/" << upShow << ")");
        CHECK(toggle_ms < 25.0);

        // Single-tile eyedropper on 4K after GPU composite (hostCompositeStale_ == true!)
        const auto te0 = std::chrono::steady_clock::now();
        const uint32_t sampled = tab.doc.sampleCompositePixel8(250, 200);
        const auto te1 = std::chrono::steady_clock::now();
        const double eyedrop_ms = std::chrono::duration<double, std::milli>(te1 - te0).count();
        CHECK((sampled >> 24) == 255u);
        INFO("4K single-tile eyedropper took " << eyedrop_ms << " ms");
        CHECK(eyedrop_ms < 5.0);

        tab.destroy_gpu(gpu);
    }
}
#endif

TEST_CASE("Vulkan GPU layer compositor adoption, zero-upload 4K toggle, and safe teardown", "[perf][vulkan]") {
    using namespace prisma::desktop;
    using namespace prismaui;

    // Declare tab BEFORE surf so surf (and its VkDevice) destroys FIRST, exercising
    // PrismaUI's device-teardown hook against outliving Documents (same order as run_app()).
    DocumentTab tab{};
    tab.init_blank(3840, 2160, 300.0, 0xFFFFFFFFu);

    std::vector<uint8_t> strokeBlk(128u * 128u * 4u);
    for (size_t i = 0; i < 128u * 128u; ++i) {
        strokeBlk[i * 4 + 0] = 200u; strokeBlk[i * 4 + 1] = 80u;
        strokeBlk[i * 4 + 2] = 190u; strokeBlk[i * 4 + 3] = 180u;
    }
    const prisma::BlendMode modes[6] = {
        prisma::BlendMode::Normal, prisma::BlendMode::Multiply, prisma::BlendMode::Overlay,
        prisma::BlendMode::SoftLight, prisma::BlendMode::Screen, prisma::BlendMode::LuminosityShineSai
    };
    for (int li = 0; li < 6; ++li) {
        prisma::Layer& nl = tab.doc.addLayer("VkArt " + std::to_string(li));
        write_rgba8_to_layer(nl, 160 + li * 420, 140 + li * 220, 128, 128, strokeBlk.data(), 4);
        tab.doc.setLayerBlend(tab.doc.count() - 1, modes[li]);
    }
    tab.doc.markAllDirty();

    void* adopted_vk_device = nullptr;
    {
        UiSurface surf;
        WindowOptions wopts{};
        wopts.title = "Prisma Vulkan Compositor Test";
        wopts.width = 640;
        wopts.height = 480;
        wopts.visible = false;
        wopts.vsync = false;
        wopts.backend = PreferredBackend::Vulkan;

        if (!surf.create_standalone(wopts, [&tab](Window& win) -> ElementPtr {
                tab.sync_gpu_texture(win.gpu());
                return canvas(
                    nullptr,
                    [&tab](Rect b, Scene& sc, PaintContext&) {
                        if (tab.gpu_tex.valid()) {
                            sc.paint_texture(b, tab.gpu_tex, {0.0f, 0.0f, 1.0f, 1.0f},
                                             false, rgb(0xFFFFFF), AlphaMode::Premultiplied);
                        }
                    }
                ).on_pre_pass([&tab](GpuContext& g) {
                    tab.run_vulkan_pre_pass(g);
                }).size_full().into_any();
            }) || !surf.window() || surf.window()->gpu().backend_kind() != GpuBackendKind::Vulkan) {
            SKIP("Vulkan backend unavailable on this system");
        }

        NativeVulkanHandles vh{};
        REQUIRE(surf.window()->gpu().get_native_vulkan_handles(vh));
        REQUIRE(vh.device != nullptr);
        adopted_vk_device = vh.device;

        // Warm-up frames populate VRAM layer tile cache directly on PrismaUI's VkDevice
        // and settle swapchain vsync mode before timing.
        surf.render_frame();
        surf.render_frame();
        REQUIRE(tab.last_sync_used_gpu_compositor);
        REQUIRE(prisma::isExternalVulkanDeviceAdopted(adopted_vk_device));
        auto* vk_comp = tab.doc.gpuCompositor();
        REQUIRE(vk_comp != nullptr);
        const uint64_t uploads_after_warmup = vk_comp->stats().tilesUploaded;
        const uint64_t presents_after_warmup = vk_comp->stats().gpuPresents;
        REQUIRE(presents_after_warmup >= 1u);
        REQUIRE(uploads_after_warmup > 0u);

        // Measure 4K 8-layer hide + show Paper toggle via real Vulkan frame pre-pass
        const auto t0 = std::chrono::steady_clock::now();
        tab.doc.setLayerVisible(0, false);
        surf.render_frame();
        const double hide_rec_ms = vk_comp->stats().lastPresentMs;
        const uint64_t up_after_hide = vk_comp->stats().tilesUploaded - uploads_after_warmup;

        tab.doc.setLayerVisible(0, true);
        surf.render_frame();
        const double show_rec_ms = vk_comp->stats().lastPresentMs;
        const uint64_t up_after_show = vk_comp->stats().tilesUploaded - uploads_after_warmup;
        const auto t1 = std::chrono::steady_clock::now();

        const double toggle_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        CHECK(up_after_hide == 0u);
        CHECK(up_after_show == 0u);
        CHECK(vk_comp->stats().gpuPresents == presents_after_warmup + 2u);
        INFO("4K 8-layer Vulkan GPU hide + show Paper (2040x2 tiles): total=" << toggle_ms
             << " ms, record=" << hide_rec_ms << "+" << show_rec_ms
             << " ms (uploaded tiles: " << up_after_hide << "/" << up_after_show << ")");
        CHECK((hide_rec_ms + show_rec_ms) < 20.0);
        CHECK(toggle_ms < 40.0);

        // Also exercise rotated GPU quad path on Vulkan (0 CPU rasterization)
        tab.view_rotation_deg = 22.5f;
        surf.render_frame();
        CHECK(tab.host_premul_rgba8.empty());
        CHECK(!tab.rotated_view_tex.valid());
    }

    // After UiSurface destroyed VkDevice, PrismaUI's teardown hook must have detached
    // VulkanComputeDevice and cleaned up VulkanLayerCompositor BEFORE vkDestroyDevice!
    CHECK(!prisma::isExternalVulkanDeviceAdopted(adopted_vk_device));
}

TEST_CASE("Fast parallel PSD direct-to-tile import and precompiled D3D11 startup", "[perf][psd]") {
    using namespace prisma::desktop;
    using namespace prismaui;

    // 1) Build a 12-layer 1600x1200 document with a folder + blend modes + sparse artwork, write to temp PSD,
    //    and verify parallel PsdReader::readIntoDocument preserves pixels, hierarchy, and runs fast!
    DocumentTab src{};
    src.init_blank(1600, 1200, 300.0, 0xFFFFFFFFu);
    auto& folder = src.doc.addFolder("Ink Group", 1);
    const uint64_t fid = folder.id;
    std::vector<uint8_t> patch(192u * 192u * 4u);
    for (size_t i = 0; i < 192u * 192u; ++i) {
        patch[i * 4 + 0] = 45u; patch[i * 4 + 1] = 135u;
        patch[i * 4 + 2] = 235u; patch[i * 4 + 3] = 210u;
    }
    for (int i = 0; i < 10; ++i) {
        prisma::Layer& l = src.doc.addLayer("Layer " + std::to_string(i), 1);
        l.parentId = (i < 5) ? fid : 0;
        l.blend = (i % 2 == 0) ? prisma::BlendMode::Multiply : prisma::BlendMode::Normal;
        write_rgba8_to_layer(l, 80 + i * 110, 60 + i * 80, 192, 192, patch.data(), 4);
    }

    const auto tmp_psd = std::filesystem::temp_directory_path() / "prisma_fast_psd_bench.psd";
    ExportOptionsConfig exp{};
    exp.format_index = 9; // PSD
    REQUIRE(export_document_file(src, tmp_psd.string(), exp));

    const auto t0 = std::chrono::steady_clock::now();
    auto opened = open_document_file(99, tmp_psd.string());
    const auto t1 = std::chrono::steady_clock::now();
    std::error_code ec;
    std::filesystem::remove(tmp_psd, ec);

    REQUIRE(opened != nullptr);
    REQUIRE(opened->doc.width() == 1600);
    REQUIRE(opened->doc.height() == 1200);
    CHECK(opened->doc.count() == src.doc.count());

    const double open_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    INFO("Parallel 12-layer 1600x1200 PSD open_document_file took " << open_ms << " ms");
    CHECK(open_ms < 250.0);

    // Verify composited pixel parity between original and fast-imported PSD
    src.doc.markAllDirty();
    src.doc.ensureHostComposite();
    opened->doc.markAllDirty();
    opened->doc.ensureHostComposite();
    CHECK(opened->doc.sampleCompositePixel8(10, 10) == src.doc.sampleCompositePixel8(10, 10));
    CHECK(opened->doc.sampleCompositePixel8(120, 100) == src.doc.sampleCompositePixel8(120, 100));

    // Verify parallel brush row preview prewarm populates all 16 factory presets cleanly & fast
    BrushLibrary lib;
    build_default_brush_library(lib);
    REQUIRE(lib.presets.size() == 16u);
    EngineBrushPreviewCache cache;
    const auto tb0 = std::chrono::steady_clock::now();
    cache.prewarm_row_thumbs_parallel(lib.presets, true);
    const auto tb1 = std::chrono::steady_clock::now();
    const double prewarm_ms = std::chrono::duration<double, std::milli>(tb1 - tb0).count();
    INFO("Parallel brush row prewarm (" << lib.presets.size() << " presets) took " << prewarm_ms << " ms");
    CHECK(cache.row_thumbs.size() == lib.presets.size());
    CHECK(prewarm_ms < 200.0);
}

#ifdef PRISMA_HAVE_WEBP
TEST_CASE("WebP lossless and lossy export/open round-trip preserves alpha and pixels", "[desktop][io][webp]") {
    using namespace prisma::desktop;

    DocumentTab src{};
    src.init_blank(96, 64, 300.0, 0x00000000u); // transparent canvas
    prisma::Layer& l0 = src.doc.layers()[0];
    std::vector<uint8_t> block(32u * 32u * 4u);
    for (size_t i = 0; i < 32u * 32u; ++i) {
        block[i * 4 + 0] = 220u; block[i * 4 + 1] = 60u;
        block[i * 4 + 2] = 140u; block[i * 4 + 3] = 180u;
    }
    write_rgba8_to_layer(l0, 16, 16, 32, 32, block.data(), 4);
    src.doc.markAllDirty();
    src.doc.ensureHostComposite();

    // 1) Lossless RGBA WebP exact round-trip
    {
        const auto tmp = std::filesystem::temp_directory_path() / "prisma_test_lossless.webp";
        ExportOptionsConfig exp{};
        exp.format_index = 11;
        exp.webp_lossless = true;
        exp.keep_alpha = true;
        REQUIRE(export_document_file(src, tmp.string(), exp));

        auto opened = open_document_file(101, tmp.string());
        std::error_code ec;
        std::filesystem::remove(tmp, ec);

        REQUIRE(opened != nullptr);
        REQUIRE(opened->doc.width() == 96);
        REQUIRE(opened->doc.height() == 64);
        opened->doc.markAllDirty();
        opened->doc.ensureHostComposite();
        CHECK(opened->doc.sampleCompositePixel8(4, 4) == 0x00000000u);
        const uint32_t px = opened->doc.sampleCompositePixel8(24, 24);
        CHECK((px & 0xFFu) == 220u);
        CHECK(((px >> 8) & 0xFFu) == 60u);
        CHECK(((px >> 16) & 0xFFu) == 140u);
        CHECK(((px >> 24) & 0xFFu) == 180u);
    }

    // 2) Lossy RGB WebP over matte (keep_alpha = false)
    {
        const auto tmp = std::filesystem::temp_directory_path() / "prisma_test_lossy.webp";
        ExportOptionsConfig exp{};
        exp.format_index = 11;
        exp.webp_lossless = false;
        exp.webp_quality = 92;
        exp.keep_alpha = false;
        exp.alpha_fill_rgba = 0xFFFFFFFFu;
        REQUIRE(export_document_file(src, tmp.string(), exp));

        auto opened = open_document_file(102, tmp.string());
        std::error_code ec;
        std::filesystem::remove(tmp, ec);

        REQUIRE(opened != nullptr);
        REQUIRE(opened->doc.width() == 96);
        REQUIRE(opened->doc.height() == 64);
        opened->doc.markAllDirty();
        opened->doc.ensureHostComposite();
        // Background matted to opaque white
        const uint32_t bg = opened->doc.sampleCompositePixel8(4, 4);
        CHECK((bg >> 24) == 255u);
        CHECK((bg & 0xFFu) > 240u);
        // Painted region blended over white
        const uint32_t fg = opened->doc.sampleCompositePixel8(24, 24);
        CHECK((fg >> 24) == 255u);
        CHECK((fg & 0xFFu) > 200u);
        CHECK(((fg >> 8) & 0xFFu) < 160u);
    }

    CHECK(is_supported_image_extension_io("art.webp"));
    CHECK(is_in_place_writable_path("art.webp"));
    CHECK(std::string(export_format_label(11)) == "WEBP");
    CHECK(std::string(export_format_default_ext(11)) == ".webp");
}
#endif

TEST_CASE("Color wheel inside right-docked RetainedView picks hue ring and SV square accurately",
          "[desktop][color_wheel][retained][regression]") {
    StudioAppState st{};
    build_default_brush_library(st.brush_lib);
    st.select_preset(st.brush_lib.find_preset_index("pen.gpen"));
    st.create_new_document(400, 300);
    st.hue_deg = 210.0f;
    st.sat = 0.72f;
    st.val = 0.92f;
    st.set_primary_from_hsv();

    struct ColorPanelRetainedView final : public prismaui::RetainedView {
        StudioAppState* st = nullptr;
        widgets::StudioPalette pal{};
        prismaui::ElementPtr render(prismaui::Window& w) override {
            return panels::build_color_panel(*st, st->current_tab(), pal, w);
        }
    };

    prismaui::WindowOptions wopts{};
    wopts.width = 1280;
    wopts.height = 760;
    wopts.visible = false;
    wopts.backend = prismaui::PreferredBackend::Software;

    prismaui::ViewHandle<ColorPanelRetainedView> vh{};
    prismaui::UiSurface surf;
    if (!surf.create_standalone(wopts, [&](prismaui::Window& w) -> prismaui::ElementPtr {
            if (!vh.valid()) {
                vh = w.create_view<ColorPanelRetainedView>();
                auto* v = w.get_view(vh);
                v->st = &st;
                v->pal = widgets::StudioPalette::obsidian();
            }
            return prismaui::div().size_full().child(
                prismaui::div().absolute().left(900.0f).top(120.0f).w(280.0f).h(320.0f)
                    .child(w.retained_view(vh).size_full())
            ).into_any();
        })) {
        SUCCEED("Headless platform window unavailable on this host");
        return;
    }

    surf.render_frame();

    // Color panel is at (900, 120, 280, 320):
    // col_hdr(24) + top_col_bar(28) + mini_sw(20) = 72 px above the 166 px tall wheel (px=7).
    const prismaui::Rect b{907.0f, 120.0f + 72.0f, 266.0f, 166.0f};
    const float cx = b.x + b.w * 0.5f;
    const float cy = b.y + b.h * 0.5f;
    const float side = std::max(40.0f, std::min(b.w, b.h) - 2.0f);
    const float outer = side * 0.5f;
    const float inner = std::max(10.0f, outer - 15.0f);
    const float mid_r = (inner + outer) * 0.5f;

    auto send_mouse = [&](prismaui::PointerAction act, prismaui::Vec2 pos, uint32_t mask) {
        prismaui::PointerEvent ev{};
        ev.pointer_id = 0;
        ev.pointer_type = prismaui::PointerType::Mouse;
        ev.action = act;
        ev.button = prismaui::MouseButton::Left;
        ev.buttons_mask = mask;
        ev.is_primary = true;
        ev.sample.position = pos;
        ev.coalesced.push_back(ev.sample);
        surf.dispatch_pointer_event(ev);
        if (auto* v = surf.window()->get_view(vh)) {
            v->invalidate_subtree();
        }
        surf.render_frame();
    };

    // 1) Click and drag inside the SV square (bottom-left -> low S, low V; top-right -> high S, high V)
    const float half_sq = std::max(8.0f, (inner - 6.0f) * 0.70710678f);
    const prismaui::Vec2 sq_start{cx - half_sq * 0.75f, cy + half_sq * 0.75f};
    const prismaui::Vec2 sq_drag{cx + half_sq * 0.80f, cy - half_sq * 0.80f};
    send_mouse(prismaui::PointerAction::Down, sq_start, prismaui::pointer_buttons::Left);
    CHECK(st.sat < 0.25f);
    CHECK(st.val < 0.25f);

    send_mouse(prismaui::PointerAction::Move, sq_drag, prismaui::pointer_buttons::Left);
    CHECK(st.sat > 0.75f);
    CHECK(st.val > 0.75f);
    send_mouse(prismaui::PointerAction::Up, sq_drag, 0u);

    // 2) Click and drag on the outer Hue ring
    const float hue_before = st.hue_deg;
    const prismaui::Vec2 ring_top{cx, cy - mid_r};
    send_mouse(prismaui::PointerAction::Down, ring_top, prismaui::pointer_buttons::Left);
    CHECK(std::fabs(st.hue_deg - hue_before) > 30.0f);
    const float hue_after_top = st.hue_deg;

    const prismaui::Vec2 ring_right{cx + mid_r, cy};
    send_mouse(prismaui::PointerAction::Move, ring_right, prismaui::pointer_buttons::Left);
    CHECK(std::fabs(st.hue_deg - hue_after_top) > 30.0f);
    send_mouse(prismaui::PointerAction::Up, ring_right, 0u);
}

TEST_CASE("Multiplayer SessionCode parsing and authoritative P2P WebSocket stroke sync",
          "[desktop][net][multiplayer]") {
    using namespace prisma::net;

    // 1) SessionCode round-trips for Cloudflare Tunnel, LAN, Hosted Server, and Raw URL
    {
        const auto cf = SessionCode::make_cloudflare("https://cool-canvas-42.trycloudflare.com", "ab3k");
        REQUIRE(cf.valid());
        CHECK(cf.code == "CF-cool-canvas-42-AB3K");
        CHECK(cf.ws_url == "wss://cool-canvas-42.trycloudflare.com");
        CHECK(cf.room_pin == "AB3K");
        const auto cf_parsed = SessionCode::parse(cf.code);
        REQUIRE(cf_parsed.valid());
        CHECK(cf_parsed.ws_url == cf.ws_url);
        CHECK(cf_parsed.room_pin == "AB3K");

        const auto lan = SessionCode::make_lan("127.0.0.1", 7777, "XY9Z");
        REQUIRE(lan.valid());
        const auto lan_parsed = SessionCode::parse(lan.code);
        REQUIRE(lan_parsed.valid());
        CHECK(lan_parsed.ws_url == "ws://127.0.0.1:7777");
        CHECK(lan_parsed.room_pin == "XY9Z");

        const auto srv = SessionCode::parse("PRISMA-ROOM42", "wss://sessions.prisma.app");
        REQUIRE(srv.valid());
        CHECK(srv.kind == SessionCode::Kind::HostedServer);
        CHECK(srv.ws_url == "wss://sessions.prisma.app/room/ROOM42");
    }

    // 2) Live localhost WebSocket Host <-> Client authoritative session
    DocumentTab host_tab{};
    host_tab.init_blank(64, 64, 72.0, 0xFFFFFFFFu);
    DocumentTab client_tab{};
    client_tab.init_blank(32, 32, 72.0, 0xFF000000u);

    SessionManager host;
    HostOptions ho{};
    ho.display_name = "HostArtist";
    ho.bind_host = "127.0.0.1";
    ho.port = 0; // Ephemeral port
    ho.room_pin = "T42K";
    ho.enable_cloudflare_tunnel = false;
    ho.authority_mode = AuthorityMode::HostP2P;

    std::string err;
    REQUIRE(host.start_host(ho, err));
    REQUIRE(host.bound_port() > 0);
    const std::string join_code = SessionCode::make_lan("127.0.0.1", host.bound_port(), "T42K").code;

    // Wrong PIN must be rejected cleanly
    {
        SessionManager bad_client;
        JoinOptions bad_jo{};
        bad_jo.display_name = "Intruder";
        bad_jo.join_code_or_url = SessionCode::make_lan("127.0.0.1", host.bound_port(), "XXXX").code;
        if (bad_client.join_session(bad_jo, err)) {
            bool rejected = false;
            for (int i = 0; i < 60 && !rejected; ++i) {
                host.poll(host_tab.doc);
                const auto r = bad_client.poll(client_tab.doc);
                if (r.disconnected) rejected = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(rejected);
        }
    }

    // Valid client connects and receives initial 64x64 .prisma document snapshot
    SessionManager client;
    JoinOptions jo{};
    jo.display_name = "GuestArtist";
    jo.join_code_or_url = join_code;
    REQUIRE(client.join_session(jo, err));

    bool welded = false;
    for (int i = 0; i < 100 && !welded; ++i) {
        host.poll(host_tab.doc);
        const auto cr = client.poll(client_tab.doc);
        if (cr.document_replaced && client.is_client_welcomed()) welded = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(welded);
    CHECK(client_tab.doc.width() == 64);
    CHECK(client_tab.doc.height() == 64);
    CHECK(host.peers().size() == 2u);
    CHECK(client.peers().size() == 2u);

    // Client proposes a red stroke -> Host commits & applies it to host_tab.doc
    SessionOp client_stroke{};
    client_stroke.kind = OperationKind::Stroke;
    client_stroke.stroke.layer_id = client_tab.doc.layers()[0].id;
    client_stroke.stroke.color_rgba8 = 0xFF0000FFu; // Red (R=255, G=0, B=0, A=255)
    client_stroke.stroke.size_px = 14.0f;
    client_stroke.stroke.hardness = 1.0f;
    client_stroke.stroke.samples = {{20.0f, 20.0f, 1.0f, 0.0f}, {28.0f, 20.0f, 1.0f, 16.0f}};
    client.submit_local_op(client_stroke);

    bool host_applied = false;
    for (int i = 0; i < 100 && !host_applied; ++i) {
        const auto hr = host.poll(host_tab.doc);
        client.poll(client_tab.doc);
        if (hr.document_mutated) host_applied = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(host_applied);
    host_tab.doc.ensureHostComposite();
    const uint32_t host_px = host_tab.doc.sampleCompositePixel8(24, 20);
    CHECK((host_px & 0xFFu) > 220u);        // R high
    CHECK(((host_px >> 8) & 0xFFu) < 40u);  // G low

    // Host broadcasts a blue stroke -> Client receives OpCommit and applies it to client_tab.doc
    SessionOp host_stroke{};
    host_stroke.kind = OperationKind::Stroke;
    host_stroke.stroke.layer_id = host_tab.doc.layers()[0].id;
    host_stroke.stroke.color_rgba8 = 0xFFFF0000u; // Blue (R=0, G=0, B=255, A=255)
    host_stroke.stroke.size_px = 14.0f;
    host_stroke.stroke.hardness = 1.0f;
    host_stroke.stroke.samples = {{44.0f, 44.0f, 1.0f, 0.0f}, {50.0f, 44.0f, 1.0f, 16.0f}};
    host.submit_local_op(host_stroke);

    bool client_applied = false;
    for (int i = 0; i < 100 && !client_applied; ++i) {
        host.poll(host_tab.doc);
        const auto cr = client.poll(client_tab.doc);
        if (cr.document_mutated) client_applied = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(client_applied);
    client_tab.doc.ensureHostComposite();
    const uint32_t cli_px = client_tab.doc.sampleCompositePixel8(47, 44);
    CHECK((cli_px & 0xFFu) < 40u);          // R low
    CHECK(((cli_px >> 16) & 0xFFu) > 220u); // B high

    // Brush status presence + Borrow (transient) + Copy (persistent) over PNET
    host.send_brush_status("Host Custom Ink", true, true);
    bool status_seen = false;
    for (int i = 0; i < 100 && !status_seen; ++i) {
        host.poll(host_tab.doc);
        const auto cr = client.poll(client_tab.doc);
        if (cr.brush_status_changed) status_seen = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(status_seen);
    bool found_host_brush = false;
    for (const auto& p : client.peers()) {
        if (p.peer_id == host.local_peer_id() && p.active_brush_name == "Host Custom Ink") {
            found_host_brush = true;
        }
    }
    CHECK(found_host_brush);

    // Client requests to BORROW host's brush; host replies with real .ptl bytes
    BrushPreset host_brush{};
    host_brush.id = "host.custom.ink";
    host_brush.name = "Host Custom Ink";
    host_brush.size_px = 42.0f;
    host_brush.hardness = 0.65f;
    host_brush.tip_id = "custom:host.custom.ink";
    host_brush.tip.width = 8;
    host_brush.tip.height = 8;
    host_brush.tip.alpha.assign(64u, 180u);

    const uint64_t borrow_req_id =
        client.request_peer_brush(host.local_peer_id(), BrushShareMode::Borrow);
    REQUIRE(borrow_req_id != 0);

    bool host_got_req = false;
    for (int i = 0; i < 100 && !host_got_req; ++i) {
        const auto hr = host.poll(host_tab.doc);
        client.poll(client_tab.doc);
        if (!hr.brush_requests.empty()) {
            const auto& req = hr.brush_requests.front();
            CHECK(req.from_peer_id == client.local_peer_id());
            CHECK(req.mode == BrushShareMode::Borrow);
            BrushResponseMessage resp{};
            resp.request_id = req.request_id;
            resp.target_peer_id = req.from_peer_id;
            resp.mode = req.mode;
            resp.brush_name = host_brush.name;
            resp.accepted = export_brush_ptl_bytes(host_brush, resp.ptl_bytes);
            REQUIRE(resp.accepted);
            host.send_brush_response(resp);
            host_got_req = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(host_got_req);

    BrushLibrary cli_lib{};
    build_default_brush_library(cli_lib);
    bool cli_got_resp = false;
    for (int i = 0; i < 100 && !cli_got_resp; ++i) {
        host.poll(host_tab.doc);
        const auto cr = client.poll(client_tab.doc);
        if (!cr.brush_responses.empty()) {
            const auto& resp = cr.brush_responses.front();
            REQUIRE(resp.accepted);
            CHECK(resp.from_peer_id == host.local_peer_id());
            CHECK(resp.mode == BrushShareMode::Borrow);
            std::vector<std::string> added;
            REQUIRE(import_ptl_bytes_into_library(resp.ptl_bytes, cli_lib, true, &added));
            REQUIRE(added.size() == 1);
            const int idx = cli_lib.find_preset_index(added[0]);
            REQUIRE(idx >= 0);
            const auto& bp = cli_lib.presets[static_cast<size_t>(idx)];
            CHECK(bp.is_transient);
            CHECK(bp.name == "Host Custom Ink");
            CHECK(bp.size_px == Approx(42.0f));
            CHECK(bp.tip.valid());
            CHECK(bp.tip.alpha[0] == 180u);
            cli_got_resp = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(cli_got_resp);

    // Transient borrowed brushes must NOT persist when saving prisma.db
    const auto tmp_db = std::filesystem::temp_directory_path() / "prisma_net_transient_test.db";
    std::error_code tec;
    std::filesystem::remove(tmp_db, tec);
    REQUIRE(save_brush_library_db(cli_lib, tmp_db));
    BrushLibrary reloaded{};
    REQUIRE(load_brush_library_db(reloaded, tmp_db));
    CHECK(reloaded.find_preset_index("host.custom.ink") < 0);
    std::filesystem::remove(tmp_db, tec);

    client.stop();
    host.stop();
}
