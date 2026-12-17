#ifndef AURA_UI_UIVIEW_H
#define AURA_UI_UIVIEW_H

#pragma once

#include <string>
#include <vector>

#include "aura/Core/Settings/SettingsStore.h"
#include "aura/UI/Backend/DrawListRenderer.h"
#include "aura/UI/Backend/WindowClipboard.h"
#include "aura/UI/Text/TextEngine.h"
#include "aura/UI/UIRoot.h"
#include "aura/UI/WindowDecoration.h"

/**
 * @file UIView.h
 * @brief AuraUI wired to a renderer and a window: the whole toolkit in one
 *        object.
 *
 * @ref UIRoot is deliberately platform-free. This is the piece that is not: it
 * owns the text engine, the draw list and the GPU backend, and feeds the tree
 * from wma. Use it when the UI is drawn by Aura3D into a wma window; drive a
 * UIRoot yourself for anything else (a test, an offscreen render, another
 * windowing layer).
 *
 * @code
 * aui::UIView ui(renderer, {.fontPath = "resources/fonts/Inter.ttf"});
 * ui.attachInput(*renderer.getWindowManager());
 *
 * auto& page = ui.root().setContent<Column>();
 * page.layout().padding = Thickness::all(24.0f);
 * page.add<Label>("AuraShell").setFontSize(32.0f);
 * page.add<Button>("Launch").clicked.connect([] { launch(); });
 *
 * renderer.run([&] {
 *     renderer.beginRenderPass();
 *     ui.render(deltaSeconds);
 *     renderer.endRenderPass();
 * });
 * @endcode
 */

namespace aura3d
{
class IRenderer;
} // namespace aura3d

namespace aura3d::ui
{

/// The scale a view may draw at and the rungs zoomStep() climbs. Normalised at construction: bounds put in order,
/// rungs sorted.
struct ViewScaling
{
    //! A broken display report must not collapse the UI to nothing or blow it up.
    f32 minContentScale = 0.25f;
    f32 maxContentScale = 8.0f;
    f32 minZoom = 0.5f;
    f32 maxZoom = 4.0f;
    f32 zoomEpsilon = 1e-3f; //! How close to a rung the zoom counts as on it.
    std::vector<f32> zoomSteps{0.5f, 0.67f, 0.8f, 0.9f, 1.0f, 1.1f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f};
    f32 minVisibleFraction = 1.0f / 3.0f; //! What setBottomInset() always leaves of the surface's height.
};

/// Construction parameters for a @ref UIView.
struct UIViewDesc
{
    /// Path to a .ttf/.otf. Empty or unreadable uses the embedded bitmap face.
    std::string fontPath;

    u32 glyphPageSize = 1024; //! Edge length of each glyph page, in texels.
    u32 maxFontSizes = 6;     //! Distinct rasterization sizes kept resident.

    Theme theme{};
    ViewScaling scaling{};

    /// Empty uses the configured window title, and follows window.title when it changes at run time, until
    /// setWindowTitle() names one.
    std::string windowTitle;
};

enum class UIViewFlags : u8
{
    None = 0,
    Drawn = 1u << 0u, //!< Clear until the first draw(), so the first frame is never skipped.
    PointerKnown = 1u << 1u,
    //! A finger is down: touch drives the pointer instead of the mouse, whose
    //! position on a touch device is stale or invented.
    TouchActive = 1u << 2u,
    WindowFocused = 1u << 3u,
    FrameHitTest = 1u << 4u,
    //! The left mouse button is down. A finger landing meanwhile is the touch that
    //! press was made up from (SDL sends that click first), so the press is taken back.
    MouseHeld = 1u << 5u,
};
INK_ENUM_FLAGS(UIViewFlags) // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)

/**
 * @class UIView
 * @brief A widget tree, drawn through an @ref IRenderer and fed from wma.
 *
 * @note Neither copyable nor movable: wma callbacks capture @c this.
 */
class UIView
{
  public:
    explicit UIView(IRenderer &renderer, const UIViewDesc &desc = UIViewDesc{},
                    std::unique_ptr<IWindowDecoration> decoration = std::make_unique<DefaultWindowDecoration>());
    ~UIView();

    UIView(const UIView &) = delete;
    UIView &operator=(const UIView &) = delete;

    /**
     * @brief Subscribes to @p window's pointer, keyboard, text and touch input.
     *
     * Bindings land in each listener's currently active input context, so push
     * a dedicated one first if the application already binds the same devices
     * there. Text input is enabled and disabled automatically, following
     * whether a field has focus -- which is what raises and lowers a soft
     * keyboard on Android.
     *
     * @param window Must outlive this object.
     */
    void attachInput(wma::IWindowManager &window);
    void detachInput();

    /// Replaces the window frame without replacing application content.
    /// nullptr disables it. Hidden on server-decorated, fullscreen and non-toplevel
    /// windows, and until attachInput() installs it as the window's hit test.
    void setWindowDecoration(std::unique_ptr<IWindowDecoration> decoration);
    [[nodiscard]] IWindowDecoration *windowDecoration() const noexcept;

    /// @{
    /// The user's zoom, on top of the display's own scale: 1 is as the display asks, 2 draws everything twice as
    /// large. Text is rasterized again at the new size, not stretched. Clamped to [0.5, 4].
    void setZoom(f32 zoom);
    [[nodiscard]] f32 zoom() const noexcept;

    /// The next (+1) or previous (-1) rung of a short ladder of sizes, 50 % to 300 %; 0 does nothing.
    void zoomStep(int direction);

    /// The zoom changed, from setZoom() or zoomStep().
    Signal<f32> zoomChanged;
    /// @}

    /// Keeps the tree out of the bottom @p pixels of the surface, in framebuffer pixels: an on-screen keyboard laid
    /// over a surface that is not resized for it. At least ViewScaling::minVisibleFraction of the surface stays.
    void setBottomInset(f32 pixels);

    /// @{
    /// Every finger, as the platform reports it, before the view acts on it. The window keeps one handler per touch
    /// event and this view owns it, so a gesture the view has no notion of (a pinch) listens here instead.
    Signal<wma::WMATouchPoint> touchDown;
    Signal<wma::WMATouchPoint> touchMoved;
    Signal<wma::WMATouchPoint> touchUp;
    /// @}

    void setWindowTitle(std::string title);
    [[nodiscard]] const std::string &windowTitle() const noexcept
    {
        return _windowTitle;
    }

    /**
     * @brief Runs the frame: animations, layout, recording and submission.
     *
     * Call between beginRenderPass() and endRenderPass(), after the scene --
     * the UI composites over it with straight alpha and no depth test.
     *
     * Only what changed is redone. A tree with nothing animating and no input
     * re-submits the vertex buffers it already built, so an idle UI costs one
     * draw call and no CPU work.
     */
    void render(f32 deltaSeconds);

    /**
     * @brief The input and animation half of render(), without drawing.
     *
     * For a caller that decides whether a frame is worth submitting at all: run
     * this, ask needsDraw(), and only then open a render pass. Input, hover,
     * focus and animation all keep advancing either way, so nothing is lost by
     * not drawing -- a shell that skips an idle frame still dispatches the
     * click that ends the idle.
     */
    void update(f32 deltaSeconds);

    /// True when update() left something that has not been drawn yet. Also true
    /// before the first draw, and while IRenderer::needsFrame() holds: a
    /// rebuilt swapchain discards the last frame even when the tree is clean.
    [[nodiscard]] bool needsDraw() const noexcept;

    /// The drawing half of render(). Call inside a render pass, after update().
    void draw();

    [[nodiscard]] UIRoot &root() noexcept
    {
        return _root;
    }
    [[nodiscard]] const UIRoot &root() const noexcept
    {
        return _root;
    }

    [[nodiscard]] Theme &theme() noexcept
    {
        return _root.theme();
    }
    [[nodiscard]] AtlasTextShaper &shaper() noexcept
    {
        return _shaper;
    }

    /// @{
    /// The last frame's output, for profiling and for tests. One draw call is
    /// the expected number for a UI that draws no images.
    [[nodiscard]] const DrawList &drawList() const noexcept
    {
        return _list;
    }
    [[nodiscard]] usize drawCallCount() const noexcept
    {
        return _backend.batchCount();
    }
    /// @}

  private:
    /// Matches the tree to the window: its size in UI units, and how many
    /// framebuffer pixels one of them is.
    void _syncSurface();

    /// Reads the cursor and dispatches a move if it went anywhere. Polled
    /// rather than bound, so the UI stays correct while the application owns
    /// the move callback (a camera, usually).
    void _syncPointer();

    IRenderer *_renderer = nullptr;

    //! Declared before _root and _backend, both of which hold a reference to
    //! it for their whole lives.
    AtlasTextShaper _shaper;

    UIRoot _root;
    DrawList _list;
    DrawListRenderer _backend;

    wma::IWindowManager *_window = nullptr;
    wma::MouseListener *_mouse = nullptr;

    //! The display's own scale (wma's getContentScale()). The tree is laid out in units that many times
    //! larger than the window's, so every position the window reports is divided by this on the way in.
    f32 _contentScale = 1.0f;

    glm::vec2 _pointer{0.0f};

    wma::TouchFingerId _finger = 0;
    ViewScaling _scaling;
    f32 _zoom = 1.0f;
    f32 _bottomInset = 0.0f;
    wma::SystemCursor _cursor = wma::SystemCursor::Default; //! What the window shows now; set only when it changes.
    UIViewFlags _flags = UIViewFlags::WindowFocused;
    //! windowDecoration() runs on every pointer move as the hit test, so the cast
    //! is redone only when the root's decoration changes.
    mutable IWindowDecoration *_decoration = nullptr;
    mutable u64 _decorationGeneration = ~u64{0};
    std::shared_ptr<void> _inputLifetime;
    //! The window's clipboard, when it has one; installed in the root for as long as input is attached.
    std::unique_ptr<WindowClipboard> _clipboard;
    std::string _windowTitle;
    //! Keeps _windowTitle on window.title while the title is the settings' own.
    SettingsWatch _titleWatch;
};

} // namespace aura3d::ui

#endif // AURA_UI_UIVIEW_H
