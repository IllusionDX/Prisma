#pragma once

#include "prismaui/prismaui.h"
#include "app_state.h"

namespace prisma::desktop::panels {

prismaui::ElementPtr build_titlebar_panel(AppState& st, DocumentTab* cur,
                                          const widgets::ThemePalette& pal,
                                          prismaui::Window& win);

prismaui::ElementPtr build_tool_strip(AppState& st, DocumentTab* cur,
                                      const widgets::ThemePalette& pal,
                                      prismaui::Window& win);

prismaui::ElementPtr build_left_dock_panel(AppState& st, DocumentTab* cur,
                                           const widgets::ThemePalette& pal,
                                           prismaui::Window& win);

prismaui::ElementPtr build_subtools_panel(AppState& st, DocumentTab* cur,
                                          const widgets::ThemePalette& pal,
                                          prismaui::Window& win);

prismaui::ElementPtr build_tool_property_panel(AppState& st, DocumentTab* cur,
                                               const widgets::ThemePalette& pal,
                                               prismaui::Window& win);

prismaui::ElementPtr build_brush_size_panel(AppState& st, DocumentTab* cur,
                                            const widgets::ThemePalette& pal,
                                            prismaui::Window& win);

prismaui::ElementPtr build_canvas_column(AppState& st, DocumentTab* cur,
                                         const widgets::ThemePalette& pal,
                                         prismaui::Window& win);

prismaui::ElementPtr build_right_dock_panel(AppState& st, DocumentTab* cur,
                                            const widgets::ThemePalette& pal,
                                            prismaui::Window& win);

prismaui::ElementPtr build_navigator_panel(AppState& st, DocumentTab* cur,
                                           const widgets::ThemePalette& pal,
                                           prismaui::Window& win);

prismaui::ElementPtr build_color_panel(AppState& st, DocumentTab* cur,
                                       const widgets::ThemePalette& pal,
                                       prismaui::Window& win);

prismaui::ElementPtr build_layers_panel(AppState& st, DocumentTab* cur,
                                        const widgets::ThemePalette& pal,
                                        prismaui::Window& win);

prismaui::ElementPtr build_status_bar(AppState& st, DocumentTab* cur,
                                      const widgets::ThemePalette& pal,
                                      prismaui::Window& win);

// Deferred dropdown overlays (titlebar menus, blend modes, layer context menu, SubTool context menu)
prismaui::ElementPtr build_menu_dropdown(AppState& st,
                                         const widgets::ThemePalette& pal,
                                         prismaui::Window& win);

prismaui::ElementPtr build_blend_mode_dropdown(AppState& st, DocumentTab* cur,
                                               const widgets::ThemePalette& pal,
                                               prismaui::Window& win);

prismaui::ElementPtr build_layer_context_menu(AppState& st, DocumentTab* cur,
                                              const widgets::ThemePalette& pal,
                                              prismaui::Window& win);

prismaui::ElementPtr build_subtool_context_menu(AppState& st,
                                                const widgets::ThemePalette& pal,
                                                prismaui::Window& win);

} // namespace prisma::desktop::panels
