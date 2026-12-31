#pragma once

#include "prismaui/prismaui.h"
#include "studio_state.h"

namespace prisma::desktop::panels {

prismaui::ElementPtr build_titlebar_panel(StudioAppState& st, DocumentTab* cur,
                                          const widgets::StudioPalette& pal,
                                          prismaui::Window& win);

prismaui::ElementPtr build_tool_strip(StudioAppState& st, DocumentTab* cur,
                                      const widgets::StudioPalette& pal,
                                      prismaui::Window& win);

prismaui::ElementPtr build_left_dock_panel(StudioAppState& st, DocumentTab* cur,
                                           const widgets::StudioPalette& pal,
                                           prismaui::Window& win);

prismaui::ElementPtr build_subtools_panel(StudioAppState& st, DocumentTab* cur,
                                          const widgets::StudioPalette& pal,
                                          prismaui::Window& win);

prismaui::ElementPtr build_tool_property_panel(StudioAppState& st, DocumentTab* cur,
                                               const widgets::StudioPalette& pal,
                                               prismaui::Window& win);

prismaui::ElementPtr build_brush_size_panel(StudioAppState& st, DocumentTab* cur,
                                            const widgets::StudioPalette& pal,
                                            prismaui::Window& win);

prismaui::ElementPtr build_canvas_column(StudioAppState& st, DocumentTab* cur,
                                         const widgets::StudioPalette& pal,
                                         prismaui::Window& win);

prismaui::ElementPtr build_right_dock_panel(StudioAppState& st, DocumentTab* cur,
                                            const widgets::StudioPalette& pal,
                                            prismaui::Window& win);

prismaui::ElementPtr build_navigator_panel(StudioAppState& st, DocumentTab* cur,
                                           const widgets::StudioPalette& pal,
                                           prismaui::Window& win);

prismaui::ElementPtr build_color_panel(StudioAppState& st, DocumentTab* cur,
                                       const widgets::StudioPalette& pal,
                                       prismaui::Window& win);

prismaui::ElementPtr build_layers_panel(StudioAppState& st, DocumentTab* cur,
                                        const widgets::StudioPalette& pal,
                                        prismaui::Window& win);

prismaui::ElementPtr build_status_bar(StudioAppState& st, DocumentTab* cur,
                                      const widgets::StudioPalette& pal,
                                      prismaui::Window& win);

// Deferred dropdown overlays (titlebar menus, blend modes, layer context menu, SubTool context menu)
prismaui::ElementPtr build_menu_dropdown(StudioAppState& st,
                                         const widgets::StudioPalette& pal,
                                         prismaui::Window& win);

prismaui::ElementPtr build_blend_mode_dropdown(StudioAppState& st, DocumentTab* cur,
                                               const widgets::StudioPalette& pal,
                                               prismaui::Window& win);

prismaui::ElementPtr build_layer_context_menu(StudioAppState& st, DocumentTab* cur,
                                              const widgets::StudioPalette& pal,
                                              prismaui::Window& win);

prismaui::ElementPtr build_subtool_context_menu(StudioAppState& st,
                                                const widgets::StudioPalette& pal,
                                                prismaui::Window& win);

} // namespace prisma::desktop::panels
