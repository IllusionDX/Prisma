#ifndef PRISMA_PAINT_DOCUMENT_H
#define PRISMA_PAINT_DOCUMENT_H

#include "paint/blend.h"
#include "paint/colorspace.h"
#include "paint/intrect.h"
#include "paint/layer.h"
#include "paint/pixelbuffer.h"
#include "paint/pixelformat.h"
#include "paint/stroketarget.h"
#include "paint/undo.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace prisma {

// What a fresh document is made at when nothing says otherwise: print resolution,
// which is what a picture headed for paper wants and what a screen ignores.
constexpr double kDefaultDpi = 300.0;
constexpr double kInchInMeters = 0.0254;

class StrokeMask;
class VulkanLayerCompositor;
struct GpuPresentSurfaceInfo;

// A layer stack (index 0 = bottom) with lazy src-over compositing. Layers are
// sparse tiles, so an untouched region costs nothing; painting marks the tiles it
// touched and only those are recomposited.
class Document : public StrokeTarget {
public:
    Document();
    ~Document() override;
    Document(Document&&) noexcept;
    Document& operator=(Document&&) noexcept;
    // A fresh document at the format and resolution asked for. The storage takes
    // the depths whose paths are already written, and a format it cannot take
    // leaves the document at RGB 8, which pixelFormat() then reports: the document
    // says what it holds rather than what was asked for.
    void reset(int w, int h, PixelFormat format = PixelFormat{}, double dpi = kDefaultDpi);
    bool valid() const { return width_ > 0 && height_ > 0; }
    int width() const { return width_; }
    int height() const { return height_; }

    // Everything the document holds, in document coordinates: the page unioned with wherever the layers'
    // pixels reach. The page is what a file is exported at and what the view shows; this is the part that
    // must not be thrown away, because a layer may legitimately carry work past the canvas edge.
    IntRect contentBounds() const;

    // Where the composite currently has pixels. It follows the layers, not the page.
    IntRect compositeExtent() const;

    // What the document stores per pixel. It reads RGBA8 for as long as the
    // tiles and the compositor are 8 bits, and saying so is what lets the
    // interface, the status bar and the save path ask the document instead of
    // each assuming it.
    PixelFormat pixelFormat() const { return format_; }

    // The resolution the document was made at, in dots per inch: what a picture
    // headed for paper carries with it, and what the status bar shows. It goes
    // into the file on the way out (a PNG's pHYs, a JPEG's density) and comes back
    // with the file on the way in.
    double dpi() const { return dpi_; }
    void setDpi(double dpi) { dpi_ = dpi > 0.0 ? dpi : kDefaultDpi; }

    // The color space the document is in, which is the profile a file it is saved into
    // carries. The depth and the space are two axes that do not touch: this says what the
    // numbers mean, not how many bits they are.
    //
    // A new document starts with none, because only the caller knows which one applies - a
    // document being made is sRGB unless it was asked for something else, and a document
    // being opened takes the file's. And it is not part of the history: changing it is a
    // conversion, and a conversion is its own step with its own design.
    const ColorSpace &colorSpace() const { return colorSpace_; }
    void setColorSpace(ColorSpace space) { colorSpace_ = std::move(space); }

    std::vector<Layer>& layers() { return layers_; }
    const std::vector<Layer>& layers() const { return layers_; }
    int count() const { return (int)layers_.size(); }

    int activeIndex() const { return active_; }
    void setActiveIndex(int i);
    Layer* active();
    const Layer* active() const;

    Layer& addLayer(const std::string& name, int at = -1);   // at < 0 = above active (or inside active folder)
    Layer& addFolder(const std::string& name = "", int at = -1);
    // Appends a layer the caller already filled in (the load path: name, flags, kind, support):
    // the document gives it pixel storage of its own format and size. No undo step - a document
    // being opened has no history to put one in.
    Layer& appendLayer(Layer&& layer);
    void removeLayer(int i);
    void moveLayer(int from, int to);   // drag-reorder; the moved layer/folder stays active
    void moveLayerTo(int from, int toInsertIndex, uint64_t newParentId);

    // Hierarchy queries (flat bottom-to-top tree: a folder sits above its contiguous descendants).
    int findLayerById(uint64_t id) const;
    int subtreeStart(int index) const;
    bool isDescendantOf(int index, uint64_t ancestorId) const;
    int layerDepth(int index) const;
    bool canClipLayer(int index) const;
    void setLayerExpanded(int index, bool expanded);
    void ensureLayerIdAtLeast(uint64_t id) { if (id > nextLayerId_) nextLayerId_ = id; }

    // The two properties the compositor reads besides the pixels. Both are
    // undoable, and both only dirty the tiles the layer actually occupies: where
    // it has no pixels it is already contributing nothing, whatever its
    // visibility or opacity.
    void setLayerVisible(int i, bool visible);
    // `mergeable` folds this into the step above when it is the same layer's
    // opacity: a slider drag is one step, not one per sample. `endEdit` closes
    // that run so the next drag starts a new one.
    void setLayerOpacity(int i, float opacity, bool mergeable = false);
    // Clip to layer below. Refused on the bottom layer, which has nothing under it
    // to clip to.
    void setLayerClipped(int i, bool clipped);
    // How the layer meets what is under it. Only the layer's own pixels read
    // differently, so only its tiles are rebuilt.
    void setLayerBlend(int i, BlendMode mode);
    void renameLayer(int i, const std::string& name);
    void endEdit() { open_ = false; }

    // A stroke and a fill commit their pixels through here rather than writing into
    // the layer themselves, which is what gets them into the history: the tiles the
    // coverage can change are captured before it writes them, so undoing puts back
    // exactly those tiles and nothing else. The coverage is per pixel, 0..255, so
    // one commit serves both tools.
    void applyStroke(int layerIndex, const StrokeMask& mask, uint32_t color, bool erase,
                     const float* inks = nullptr, BlendMode blend = BlendMode::Normal);
    void applyFill(int layerIndex, const TileGrid<1>& coverage, uint32_t color,
                   const float* inks = nullptr);

    // Clears a layer to nothing, as one undo step. A fill whose color has no alpha blends
    // nothing, so clearing is the erase path and not a fill.
    void clearLayer(int layerIndex);

    // StrokeTarget: what a stroke asks of the surface it lands on. The painter goes
    // through these, so the same stroke can be painted where the document is or on a
    // worker that hands the canvas its coverage.
    void publish(const StrokePreview& preview) override;
    void commit(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                const float* inks) override;
    bool commitGpuResidentStroke(int layer, const VulkanStrokePool* strokePool,
                                 uint32_t color, bool erase,
                                 const float* inks) override;
    void beginStroke(int layer) override { beginSurface(layer); }
    void revertStroke() override { revertSurface(); }
    void endStroke() override { endSurface(); }
    void commitLive(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                    const float* inks, BlendMode blend) override;
    void dropPreview(const StrokeMask* mask) override;
    Document* document() override { return this; }
    // Samples an average 8-bit straight RGBA pixel from the active layer around (x, y)
    // for wet Color Mixing / Smear brushes. Returns 0 if the region is transparent.
    uint32_t sampleActiveLayer8(float x, float y, float radius) const;
    // The same average over the dab's whole footprint, weighted by coverage, after a box
    // blur of `blurRadius` pixels mixed back towards the sharp patch by `extension`
    // (1 = sharp, 0 = the blur alone). Returns 0 if the region is transparent.
    uint32_t sampleActiveLayerMix(float x, float y, float radius, float hardness,
                                  int blurRadius, float extension) const;
    // The active layer's pixel at (x, y) as straight colour and alpha; false when there is
    // nothing to read there (no layer, a folder, or a tile that was never written).
    bool activeLayerPixel(int x, int y, float &r, float &g, float &b, float &a) const;
    // Commits coverage whose colour is per pixel: every pixel takes the colour the plane
    // holds for it (`colours`, straight RGB) instead of one colour for the whole mask.
    void commitLiveColour(int layer, const StrokeMask& mask, const TileGrid<4, float>& colours,
                          float alphaScale, const float* inks, BlendMode blend) override;

    // Reference layer flag (for Anti-overflow "Do not cross lines of reference layer").
    bool layerReference(int index) const;
    void setLayerReference(int index, bool reference);
    // Lock layer flag (prevents painting, fills, clears, transforms, and destructive merges).
    bool layerLocked(int index) const;
    bool isLayerEffectivelyLocked(int index) const;
    void setLayerLocked(int index, bool locked);
    // Lock transparent pixels (Alpha Lock): preserves existing alpha on edits.
    bool layerAlphaLock(int index) const;
    void setLayerAlphaLock(int index, bool alphaLock);
    // Non-destructive Correction / Adjustment Layers (Hue/Sat/Lum, Brightness/Contrast, Levels, Invert).
    int addCorrectionLayer(CorrectionKind kind, const CorrectionParams& params, const std::string& name = "");
    CorrectionParams layerCorrectionParams(int index) const;
    void setLayerCorrectionParams(int index, const CorrectionParams& params, bool recordUndo = true);
    bool anyActiveCorrectionLayer() const;
    // Destructive Filter: Gaussian Blur (interactive live preview session with atomic Undo).
    bool beginGaussianBlur();
    void previewGaussianBlur(float radiusPx);
    void commitGaussianBlur();
    void cancelGaussianBlur();
    bool isGaussianBlurActive() const;
    // Basic stack operations (all atomic and undoable).
    int duplicateLayer(int index);
    bool canMergeDown(int index) const;
    bool mergeDown(int index);
    bool mergeVisible();
    bool flattenImage();
    // Layer Masks (CSP / Photoshop style: sparse 8-bit coverage, 255=reveal, 0=hide).
    bool layerHasMask(int index) const;
    bool layerMaskEnabled(int index) const;
    bool layerEditingMask(int index) const;
    bool createLayerMask(int index, bool hideAll = false);
    bool deleteLayerMask(int index);
    bool applyLayerMask(int index);
    bool invertLayerMask(int index);
    void setLayerMaskEnabled(int index, bool enabled);
    void setLayerEditingMask(int index, bool editing);
    bool anyActiveLayerMask() const;
    bool buildReferenceBarrierMask(int startX, int startY, int tolerance, TileGrid<1>& outAllowed) const;
    void eraseAllVisibleLayers(const StrokeMask& mask);

    // ---- Selection mask (sparse 128x128 8-bit coverage mask) ----
    enum class SelectionOp : int32_t {
        Replace = 0,
        Add = 1,
        Subtract = 2,
        Intersect = 3
    };
    bool hasSelection() const { return hasSelection_; }
    bool hasActiveSelection() const { return hasSelection_ || hasSelectionPreview_; }
    uint64_t selectionRevision() const { return selectionRevision_; }
    void selectRect(int x, int y, int w, int h, SelectionOp op = SelectionOp::Replace);
    void selectLasso(const float* xyPoints, int pointCount, SelectionOp op = SelectionOp::Replace);
    void setSelectionPreviewRect(int x, int y, int w, int h, SelectionOp op = SelectionOp::Replace);
    void setSelectionPreviewLasso(const float* xyPoints, int pointCount, SelectionOp op = SelectionOp::Replace);
    void clearSelectionPreview();
    void selectAll();
    void clearSelection();
    void invertSelection();
    void fillSelection(int layerIndex, uint32_t colorRgba);
    void selectMagicWand(int x, int y, int tolerance, bool sampleAllLayers, SelectionOp op = SelectionOp::Replace);
    void expandSelection(int deltaPx);
    void featherSelection(int radiusPx);
    bool copySelectionToClipboard();
    bool cutSelectionToClipboard();
    bool pasteClipboardToNewLayer();
    static bool hasClipboardImage();
    bool copyActiveSelectionMaskR8(std::vector<uint8_t>& outMask, int& outW, int& outH) const;
    // Direct read-only view of the sparse active selection mask (or null if none).
    const TileGrid<1>* activeSelectionMaskGrid() const {
        if (hasSelectionPreview_) return &selectionPreviewMask_;
        if (hasSelection_) return &selectionMask_;
        return nullptr;
    }

    // ---- Gradient Tool (Multi-stop Linear / Radial / Reflected / Conical; layers & masks) ----
    enum class GradientShape : int32_t {
        Linear = 0,
        Radial = 1,
        Reflected = 2,
        Conical = 3
    };
    enum class GradientRepeat : int32_t {
        None = 0,
        Repeat = 1,
        Mirror = 2
    };
    enum class GradientColorSpace : int32_t {
        Rgb = 0,
        Oklab = 1
    };
    struct GradientStop {
        float position = 0.0f; // 0..1
        uint32_t rgba = 0xFFFFFFFFu;
    };
    bool applyGradient(int layerIndex, float x0, float y0, float x1, float y1,
                       const GradientStop* stops, int stopCount,
                       GradientShape shape, GradientRepeat repeat,
                       BlendMode blend, GradientColorSpace colorSpace,
                       float opacity, bool reverse, bool dither);

    // ---- Canvas / Image Geometry (Resize Image, Resize Canvas, Crop, Rotate/Flip Canvas) ----
    enum class ResizeInterpolation : int32_t {
        Nearest = 0,
        Bilinear = 1,
        Bicubic = 2,
        Lanczos3 = 3
    };
    enum class CanvasTransformOp : int32_t {
        Rotate90CW = 0,
        Rotate180 = 1,
        Rotate90CCW = 2,
        FlipHorizontal = 3,
        FlipVertical = 4
    };
    bool resizeImage(int newW, int newH, double newDpi,
                     ResizeInterpolation interp = ResizeInterpolation::Lanczos3,
                     bool resamplePixels = true);
    bool resizeCanvas(int newW, int newH, int offsetX, int offsetY);
    bool cropToSelection();
    bool transformCanvas(CanvasTransformOp op);

    // ---- Displacement-field Multi-Layer Liquify ----
    enum class LiquifyMode : int32_t {
        Push = 0,
        Expand = 1,
        Pinch = 2,
        TwirlCW = 3,
        TwirlCCW = 4,
        Reconstruct = 5
    };
    void beginLiquify(bool multiLayer);
    void dabLiquify(float x, float y, float prevX, float prevY,
                    float radius, float strength, float hardness,
                    LiquifyMode mode, float pressure = 1.0f);
    void endLiquify();
    void cancelLiquify();
    bool isLiquifyActive() const;

    // ---- Projective Free Transform (Scale / Rotate / Skew / Perspective) ----
    struct TransformOverlay {
        bool active = false;
        float quad[8] = {};       // TLx, TLy, TRx, TRy, BRx, BRy, BLx, BLy (document px)
        float pivotX = 0.0f;
        float pivotY = 0.0f;
        int32_t hoverHandle = -1; // -1=none, 0..3=TL/TR/BR/BL, 4..7=N/E/S/W, 8=Pivot
    };
    bool beginTransform(int32_t outBoundsXywh[4]);
    void updateTransform(const float quad[8], int32_t interpMode,
                         float pivotX, float pivotY, int32_t hoverHandle);
    void setTransformOverlay(const float quad[8], float pivotX, float pivotY, int32_t hoverHandle);
    void commitTransform();
    void cancelTransform();
    bool isTransformActive() const;
    TransformOverlay transformOverlay() const;

    // ---- Magic Fill Brush (interactive lineart-bounded region flatting) ----
    void beginMagicFill(int32_t linesFrom, int32_t tolerance, int32_t gapClosing,
                        bool underLines, bool eraseMode, uint32_t colorRgba);
    void dabMagicFill(float x, float y, float prevX, float prevY, float radius);
    void endMagicFill();
    void cancelMagicFill();
    bool isMagicFillActive() const;

    // A paint engine that colors pixels for itself - MyPaint, a smudge - hands
    // its stroke back tile by tile through here: the tile's key in the layer's own
    // tiling and its pixels as straight (not premultiplied) RGBA at 16 bits. The
    // tiles are captured before the write, so the whole stroke is one step of
    // history like any other. Only a four-channel layer takes it: an inks layer
    // has nowhere to put an RGB surface, so those tiles are left alone.
    struct SurfaceTile {
        uint64_t key = 0;
        std::vector<uint16_t> rgba;
    };
    void applySurface(int layerIndex, const std::vector<SurfaceTile>& tiles);
    // An engine that colors pixels for itself and has to show them as it goes - a
    // MyPaint brush, which dabs on its own schedule - opens its stroke here, hands
    // the tiles it has just written to applySurface as it goes, and closes it at
    // the end. Open, the first touch of each tile is captured for the one step the
    // whole stroke is, and the writes show at once; a stroke committed in one call
    // without opening still records a step of its own.
    void beginSurface(int layerIndex);
    void revertSurface();
    void endSurface();

    // Every edit above records a step, so the layer stack and the pixels are both
    // undoable. Undo and redo are the same swap seen from either end.
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void undo();
    void redo();
    void clearHistory();
    // Whether the document has changed since it was last saved. Every step is given an id
    // as it is recorded, and a save remembers the id that was on top of the stack: a fresh
    // document is saved, undoing back to where a save was taken counts as saved again, and
    // a step the budget dropped can never be returned to, so that document stays changed.
    void markSaved();
    bool isModified() const { return currentStepId() != savedStepId_; }
    size_t currentStepId() const { return undoIds_.empty() ? 0 : undoIds_.back(); }
    // What the history is holding, in bytes. The budget is measured in bytes rather
    // than steps, so this is what says whether a step was worth its keep.
    size_t historyBytes() const;
    // What the history may hold before the oldest steps are given up. It is a policy about
    // the history rather than part of what is being edited, so a document keeps it across a
    // reset: changing it is what the Performance page does, and it takes effect at once.
    size_t historyBudget() const { return historyBudget_; }
    void setHistoryBudget(size_t bytes);

    void markAllDirty();
    void markDirty(int x0, int y0, int x1, int y1);
    // The tiles a layer occupies, as a rectangle. An edit that only reaches into
    // one layer changes nothing outside them, which is what keeps adding a layer
    // or hiding one from rebuilding the whole canvas.
    void markDirtyLayer(const Layer& layer);
    // A layer's own pixels changed, so it and the clipped layers standing on it
    // are rebuilt. The chain stops at the first layer that is not clipped.
    void markDirtyClipChain(int index);
    // Everything from `index` up, for the edits that rearrange the stack and where
    // which layer stands on which is not worth working out.
    void markDirtyFrom(int index);
    void recomposite();
    bool gpuCompositing() const { return gpuCompositing_; }
    void setGpuCompositing(bool enabled) { gpuCompositing_ = enabled; }
    bool willUseGpuCompositorForPreview() const;
    VulkanLayerCompositor* gpuCompositor();
    void syncGpuLayerToHost(int layerIndex);
    void syncAllGpuLayersToHost();
    // Zero-copy direct GPU presentation (external VkImage + binary semaphores).
    bool ensureGpuPresentSurface(GpuPresentSurfaceInfo& outInfo, int slotIndex = 0);
    bool recompositeToGpuPresentSurface(bool waitForPresentDone, int* outPresentedTiles = nullptr, int slotIndex = 0);
    void releaseGpuPresentSurface();
    bool hasPendingDirtyTiles() const { return !viewportDirtyPending_.empty(); }
    bool recordGpuCompositeIntoImageLocked(void* vkCmdBuf,
                                           void* vkTargetImage,
                                           int targetWidth,
                                           int targetHeight,
                                           int targetInitialLayout,
                                           bool fullPopulate,
                                           bool& outWroteComposite);
    // Acquires VulkanComputeDevice::mutex(), records dirty-tile Vulkan GPU compositing directly into
    // `vkTargetImage` on `vkCmdBuf`, and tracks `vkFrameFence` for frame-in-flight synchronization.
    bool recordGpuCompositeIntoVulkanImage(void* vkCmdBuf,
                                           void* vkTargetImage,
                                           int targetWidth,
                                           int targetHeight,
                                           int targetInitialLayout,
                                           bool fullPopulate,
                                           void* vkFrameFence,
                                           bool& outWroteComposite);
    // Composites pending viewport dirty tiles (or all tiles if fullPopulate) on the host
    // into premultiplied RGBA8 and invokes `uploadFn` once per tile. Shared by D3D11 and OpenGL3 viewports.
    using ViewportTileUploadFn = void (*)(void* user, int x, int y, int w, int h,
                                          const uint8_t* premulRgba8, int rowPitchBytes);
    bool consumeViewportDirtyTilesPremulRgba8(bool fullPopulate, ViewportTileUploadFn uploadFn, void* user);
    void ensureHostComposite();

    // Per-layer tile invalidation delta consumed by external GPU compositors (e.g. D3D11 on PrismaUI)
    // so toggling visibility, opacity, blend mode, clipping, or layer order uploads ZERO pixels.
    struct ExternalTileInvalidation {
        bool fullInvalidation = true;
        std::unordered_map<uint64_t, std::unordered_set<uint64_t>> dirtyColorTiles;
        std::unordered_map<uint64_t, std::unordered_set<uint64_t>> dirtyMaskTiles;
    };
    void consumeExternalTileInvalidations(ExternalTileInvalidation& out);
    void markExternalLayerPixelsDirty(int layerIndex);
    void markExternalAllDirty();
    // Drains pending viewport dirty tiles (or all document tiles if `fullPopulate`) for an external
    // GPU compositor and marks host composite lazily stale.
    void takeViewportDirtyTilesForExternalGpu(bool fullPopulate, std::vector<TileCoord>& outTiles);
    // Samples a single composited RGBA8 pixel, recompositing ONLY its 64x64 tile if host composite is stale.
    uint32_t sampleCompositePixel8(int x, int y);
    const PixelBuffer& composite() const { return composite_; }
    // The composite at its own depth, for the callers that have to walk it. The
    // visitor runs once per call and the loop inside it is the depth's own.
    template <typename Fn> decltype(auto) visitComposite(Fn&& fn) const {
        return std::visit(std::forward<Fn>(fn), composite_.data());
    }
    // One composite pixel as the interface's 8-bit color: exact at 8 bits, and a
    // quantisation at any deeper one, which is all the interface can show.
    uint32_t compositePixel8(int x, int y) const;

    // Composite tiles touched since the last call, for texture updates.
    std::vector<TileCoord> takeDirtyTiles();

    // Linearized compositing program shared between CPU and Vulkan GPU compositors so
    // nested folders, clipped folders, and clipping-to-folder produce identical results.
    enum class CompositeOpKind : uint32_t {
        PushGroup = 0,
        Layer = 1,
        PopGroup = 2,
    };
    struct CompositeOp {
        uint32_t kind = 0;       // CompositeOpKind
        uint32_t layerIndex = 0; // Layer: index in layers_
        uint32_t blendMode = 0;  // Layer / PopGroup: BlendMode
        uint32_t clip = 0;       // Layer / PopGroup: 0 = normal, 1 = source-atop clip
        float opacity = 1.0f;    // PopGroup: group opacity (folder.opacity or 1.0)
        uint32_t pad0 = 0;
        uint32_t pad1 = 0;
        uint32_t pad2 = 0;
    };
    static int buildCompositeProgram(const std::vector<Layer>& layers,
                                     std::vector<CompositeOp>& outOps);

    // The strokes in progress, bottom to top: the composite folds them over their layers in
    // this order. One for a canvas painting by hand, one per session still in flight when the
    // strokes are painted on a worker.
    const std::vector<StrokePreview>& previews() const { return previews_; }
    void setPreviews(std::vector<StrokePreview> previews) { previews_ = std::move(previews); }

private:
    void recompositeTile(const TileCoord& c);
    bool canUseGpuCompositor() const;
    bool tryGpuRecomposite();
    // The viewport's path for a document deeper than RGBA8, which the VRAM compositor does
    // not take: host composite for the requested tiles, then the premultiplied eight-bit
    // copy uploaded into the viewport's image.
    bool recordHostCompositeIntoImageLocked(void* vkCmdBuf, void* vkTargetImage, int targetWidth,
                                            int targetHeight, int targetInitialLayout,
                                            bool fullPopulate, bool& outWroteComposite);
    // One tile of composite at the depth the document stores, which is the only
    // place the pixel loop is written for a type rather than for a byte.
    template <typename Grid> void recompositeTileAt(const TileCoord& c, Grid& composite,
                                                    const std::vector<CompositeOp>* prebuiltOps = nullptr);
    template <typename Grid> void recompositeTileToPtr(const TileCoord& c,
                                                       const std::vector<CompositeOp>& ops,
                                                       typename Grid::Channel* outData,
                                                       bool& outIsZero) const;
    void noteLayerTilesMutated(uint64_t layerId, const std::vector<uint64_t>& keys);
    void noteLayerMaskTilesMutated(uint64_t layerId, const std::vector<uint64_t>& keys);
    void noteAllLayersMutated();
    // Both pixel tools end up here: capture, write, say what changed, record. With a
    // stroke surface open for this layer the capture goes into that stroke's one step
    // instead of a step of its own, which is what lets a build-up stroke land dab by
    // dab and still undo as a single gesture.
    void applyMask(int layerIndex, const TileGrid<1>& coverage, uint32_t color, bool erase,
                   const float* inks = nullptr, BlendMode blend = BlendMode::Normal);
    void applyMask(int layerIndex, const TileGrid<1, float>& coverage, uint32_t color, bool erase,
                   const float* inks = nullptr, BlendMode blend = BlendMode::Normal);
    template <typename MaskT>
    void applyMaskImpl(int layerIndex, const TileGrid<1, MaskT>& coverage, uint32_t color,
                       bool erase, const float* inks, BlendMode blend);
    void pushStep(Step step, bool mergeable = false);
    void noteApplied(const Step& step);
    // The tiles an edit touched, as dirty: each one's own rect rather than the
    // bounding box of all of them, which on a long diagonal is a lot of canvas.
    void markDirtyTiles(const std::vector<TileState>& tiles);
    void trimHistory();

    int width_ = 0, height_ = 0;
    PixelFormat format_ = PixelFormat{};    // RGB 8 until the deeper paths land
    ColorSpace colorSpace_;               // empty until the caller says which one
    double dpi_ = kDefaultDpi;
    std::vector<Layer> layers_;
    PixelBuffer composite_;
    std::vector<StrokePreview> previews_;
    std::vector<TileCoord> dirtyTiles_;
    // History. The stacks are LIFO and hold the steps in the order they were made,
    // which is what lets a record refer to a layer by index.
    std::vector<Step> undo_, redo_;
    // The id of each step, in the same order as the stacks, so that what a save was taken
    // at can be remembered: undo and redo move an id from one side to the other exactly as
    // they move the step.
    std::vector<size_t> undoIds_, redoIds_;
    size_t stepSerial_ = 0;        // ids are handed out in order and never reused
    size_t savedStepId_ = 0;       // where the last save was taken; 0 is "nothing recorded"
    size_t historyBudget_ = kHistoryBudgetBytes;
    bool open_ = false;             // an edit run is in progress, so it may merge
    // An engine's own stroke, while it is being painted: the closed layer, the
    // tiles already captured for it, and the step they will become.
    bool surfaceOpen_ = false;
    int surfaceLayer_ = -1;
    bool surfaceEditingMask_ = false;
    TileEdit surfaceEdit_;
    MaskTileEdit surfaceMaskEdit_;
    std::unordered_set<uint64_t> surfaceCaptured_;
    // A run the compositor handles in one go. A base and the clipped layers
    // stacked on it are built in a buffer of their own and put down once, so they
    // all clip to that base's alpha instead of to each other's; a layer with
    // nothing clipped to it is a run of one.
    struct LayerRun {
        int base = 0;
        int count = 1;
    };

    // Reused by recompositeTile so the hot loop allocates nothing. The layer
    // pointers are untyped because the loop that reads them is entered once per
    // tile at the document's own channel type.
    std::vector<const void*> layerTiles_;
    std::vector<const void*> layerMaskTiles_;
    std::vector<float> layerOpacity_;
    std::vector<BlendMode> layerBlend_;
    std::vector<LayerRun> runs_;
    std::vector<CompositeOp> compositeOps_;
    int active_ = 0;
    uint64_t nextLayerId_ = 0;
    bool gpuCompositing_ = true;
    bool hostCompositeStale_ = false;
    std::unique_ptr<VulkanLayerCompositor> gpuCompositor_;
    // The tiles that changed, as tiles and not as the rectangle they span: a long diagonal
    // stroke's rectangle is most of the canvas, and recompositing all of it is a stall.
    std::vector<TileCoord> dirtyPending_;
    std::unordered_set<uint64_t> dirtyPendingKeys_;
    // Independent dirty queue for native GPU viewports so host-side readbacks
    // (Navigator, color picker, flood fill) never steal tiles before the viewport presents them.
    std::vector<TileCoord> viewportDirtyPending_;
    std::unordered_set<uint64_t> viewportDirtyPendingKeys_;
    std::vector<uint8_t> premulScratch_;
    ExternalTileInvalidation externalInvalidation_{};

    // Sparse selection mask + live rubberband preview mask (for Marquee / Lasso drag).
    TileGrid<1> selectionMask_;
    TileGrid<1> selectionPreviewMask_;
    bool hasSelection_ = false;
    bool hasSelectionPreview_ = false;
    uint64_t selectionRevision_ = 1;

    struct LiquifySession;
    struct LiquifySessionDeleter { void operator()(LiquifySession* p) const; };
    std::unique_ptr<LiquifySession, LiquifySessionDeleter> liquify_;

    struct TransformSession;
    struct TransformSessionDeleter { void operator()(TransformSession* p) const; };
    std::unique_ptr<TransformSession, TransformSessionDeleter> transform_;

    struct MagicFillSession;
    struct MagicFillSessionDeleter { void operator()(MagicFillSession* p) const; };
    std::unique_ptr<MagicFillSession, MagicFillSessionDeleter> magicFill_;

    struct BlurSession;
    struct BlurSessionDeleter { void operator()(BlurSession* p) const; };
    std::unique_ptr<BlurSession, BlurSessionDeleter> blur_;
};

} // namespace prisma

#endif // PRISMA_PAINT_DOCUMENT_H
