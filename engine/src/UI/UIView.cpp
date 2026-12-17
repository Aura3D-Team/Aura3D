#include "aura/UI/UIView.h"

#include <algorithm>
#include <limits>
#include <ranges>
#include <string>
#include <utility>

#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/IRenderer.h"
#include "aura/UI/Text/Utf8.h"

namespace aura3d::ui
{

namespace
{

//! std::clamp is undefined for a reversed range, so a caller's bounds are put in order rather than trusted.
[[nodiscard]] ViewScaling normalized(ViewScaling scaling)
{
    if (scaling.minContentScale > scaling.maxContentScale)
        std::swap(scaling.minContentScale, scaling.maxContentScale);
    if (scaling.minZoom > scaling.maxZoom)
        std::swap(scaling.minZoom, scaling.maxZoom);
    scaling.minContentScale = std::max(scaling.minContentScale, std::numeric_limits<f32>::min());
    scaling.minVisibleFraction = std::clamp(scaling.minVisibleFraction, 0.0f, 1.0f);
    std::ranges::sort(scaling.zoomSteps);
    return scaling;
}

[[nodiscard]] PointerButton toPointerButton(i32 button) noexcept
{
    switch (button)
    {
    case wma::MouseButton::WMARight:
        return PointerButton::Right;
    case wma::MouseButton::WMAMiddle:
        return PointerButton::Middle;
    default:
        break;
    }

    return PointerButton::Left;
}

} // namespace

UIView::UIView(IRenderer &renderer, const UIViewDesc &desc, std::unique_ptr<IWindowDecoration> decoration)
    : _renderer(&renderer),
      _shaper(TextShaperDesc{.fontPath = desc.fontPath, .pageSize = desc.glyphPageSize, .maxPages = desc.maxFontSizes}),
      _root(_shaper, desc.theme), _backend(renderer, _shaper), _scaling(normalized(desc.scaling)),
      _windowTitle(desc.windowTitle.empty() && renderer.settings() ? renderer.settings()->windowTitle()
                                                                   : desc.windowTitle)
{
    _zoom = std::clamp(_zoom, _scaling.minZoom, _scaling.maxZoom);
    //! The handler holds the settings, not the renderer: a UIView kept past Engine::switchBackend() outlives its
    //! renderer, but never the settings.
    if (const AuraSettings *settings = renderer.settings(); settings && desc.windowTitle.empty())
        _titleWatch = settings->watch(setting::windowTitle,
                                      [this, settings](const std::string &)
                                      {
                                          //! windowTitle() puts the application's name in for an empty one.
                                          _windowTitle = settings->windowTitle();
                                      });
    _root.setDecoration(std::move(decoration));
    if (!desc.windowTitle.empty())
        if (auto *window = _renderer->getWindowManager())
            window->setTitle(_windowTitle.c_str());
    _syncSurface();
}

UIView::~UIView()
{
    detachInput();
}

void UIView::setWindowDecoration(std::unique_ptr<IWindowDecoration> decoration)
{
    _root.setDecoration(std::move(decoration));
    _syncSurface();
}

IWindowDecoration *UIView::windowDecoration() const noexcept
{
    if (_decorationGeneration != _root.decorationGeneration())
    {
        _decoration = dynamic_cast<IWindowDecoration *>(_root.decoration());
        _decorationGeneration = _root.decorationGeneration();
    }
    return _decoration;
}

void UIView::setWindowTitle(std::string title)
{
    _titleWatch.reset();
    _windowTitle = std::move(title);
    if (auto *window = _renderer->getWindowManager())
        window->setTitle(_windowTitle.c_str());
    _syncSurface();
}

void UIView::detachInput()
{
    _inputLifetime.reset();
    _root.cancelInput();
    _root.setClipboard(nullptr);
    _clipboard.reset();
    if (_window)
    {
        _window->setTextInputEnabled(false);
        _window->setHitTest({});
    }
    INK_FLAG_CLEAR(_flags, UIViewFlags::FrameHitTest);
    if (_mouse && _cursor != wma::SystemCursor::Default)
        _mouse->setSystemCursor(wma::SystemCursor::Default);
    _cursor = wma::SystemCursor::Default;
    _window = nullptr;
    _mouse = nullptr;
    INK_FLAG_CLEAR(_flags, UIViewFlags::TouchActive | UIViewFlags::PointerKnown | UIViewFlags::MouseHeld);
}

// -----------------------------------------------------------------------------
// Input
// -----------------------------------------------------------------------------

void UIView::attachInput(wma::IWindowManager &window)
{
    detachInput();
    _inputLifetime = std::make_shared<u8>(0);
    const std::weak_ptr<void> alive = _inputLifetime;
    _window = &window;
    _mouse = &window.getMouseListener();

    if (window.isClipboardSupported())
    {
        _clipboard = std::make_unique<WindowClipboard>(window);
        _root.setClipboard(_clipboard.get());
    }

    //! The decoration's regions drive native move, resize and caption double-click.
    if (window.setHitTest(
            [this](f64 x, f64 y)
            {
                const IWindowDecoration *decoration = windowDecoration();
                return decoration && decoration->visibility() == Visibility::Visible
                           ? decoration->windowHit(glm::vec2{static_cast<f32>(x), static_cast<f32>(y)} / _contentScale)
                           : wma::WindowHit::Client;
            }))
        INK_FLAG_SET(_flags, UIViewFlags::FrameHitTest);
    _syncSurface();

    for (const i32 button : {wma::MouseButton::WMALeft, wma::MouseButton::WMARight, wma::MouseButton::WMAMiddle})
    {
        _mouse->addButtonAction(
            button, wma::MouseAction{[this, button, alive]()
                                     {
                                         if (alive.expired() || INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive))
                                             return;
                                         //! The cursor is read here rather than
                                         //! trusted from the last frame: a
                                         //! click is where the pointer is now.
                                         _syncPointer();
                                         _root.pointerDown(_pointer, toPointerButton(button),
                                                           _window->getKeyboardListener().modifiers());
                                         if (button == wma::MouseButton::WMALeft)
                                             INK_FLAG_SET(_flags, UIViewFlags::MouseHeld);
                                     },
                                     [this, button, alive]()
                                     {
                                         if (alive.expired())
                                             return;
                                         if (button == wma::MouseButton::WMALeft)
                                             INK_FLAG_CLEAR(_flags, UIViewFlags::MouseHeld);
                                         if (INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive))
                                             return;
                                         _syncPointer();
                                         _root.pointerUp(_pointer, toPointerButton(button),
                                                         _window->getKeyboardListener().modifiers());
                                     }});
    }

    wma::KeyboardListener &keyboard = window.getKeyboardListener();

    keyboard.setKeyEventAction(wma::KeyEventCallback::from(
        [this, alive](const wma::WMAKeyEvent &event)
        {
            if (alive.expired())
                return;
            if (event.isPressOrRepeat())
                _root.keyDown(event.key, event.mods, event.state == wma::KeyState::Repeat);
            else
                _root.keyUp(event.key, event.mods);
        }));

    keyboard.setTextInputAction(wma::TextInputCallback::from(
        [this, alive](wma::Codepoint codepoint)
        {
            if (alive.expired())
                return;
            //! One codepoint at a time, so no buffer has to survive between the
            //! platform's callback and the next frame.
            std::string encoded;
            utf8::append(encoded, codepoint);
            _root.textInput(encoded);
        }));

    wma::TouchListener &touch = window.getTouchListener();

    const auto trackFinger = [this](const wma::WMATouchPoint &point)
    {
        _pointer = glm::vec2{static_cast<f32>(point.x), static_cast<f32>(point.y)} / _contentScale;
        INK_FLAG_SET(_flags, UIViewFlags::PointerKnown);
    };

    touch.setDownAction(wma::TouchInputCallback::from(
        [this, alive, trackFinger](const wma::WMATouchPoint &point)
        {
            if (alive.expired())
                return;
            touchDown.emit(point);
            if (INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive))
                return;
            _finger = point.fingerId;
            trackFinger(point);
            INK_FLAG_SET(_flags, UIViewFlags::TouchActive);
            if (INK_FLAG_CHECK(_flags, UIViewFlags::MouseHeld))
            {
                //! Without this every tap is a double click, which selects a word in a text field.
                INK_FLAG_CLEAR(_flags, UIViewFlags::MouseHeld);
                _root.cancelPress();
            }

            //! A finger arrives already on the widget, so hover has to be
            //! established before the press or the press has nothing to land on.
            _root.pointerMoved(_pointer);
            _root.pointerDown(_pointer, PointerButton::Left, {}, PointerKind::Touch);
        }));

    touch.setMoveAction(wma::TouchInputCallback::from(
        [this, alive, trackFinger](const wma::WMATouchPoint &point)
        {
            if (alive.expired())
                return;
            touchMoved.emit(point);
            if (!INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive) || point.fingerId != _finger)
                return;
            trackFinger(point);
            _root.pointerMoved(_pointer);
        }));

    touch.setUpAction(wma::TouchInputCallback::from(
        [this, alive, trackFinger](const wma::WMATouchPoint &point)
        {
            if (alive.expired())
                return;
            touchUp.emit(point);
            if (!INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive) || point.fingerId != _finger)
                return;
            trackFinger(point);
            _root.pointerUp(_pointer, PointerButton::Left, {}, PointerKind::Touch);
            _root.pointerLeft();
            INK_FLAG_CLEAR(_flags, UIViewFlags::TouchActive);
        }));
}

void UIView::setZoom(f32 zoom)
{
    zoom = std::clamp(zoom, _scaling.minZoom, _scaling.maxZoom);
    if (zoom == _zoom)
        return;
    _zoom = zoom;
    zoomChanged.emit(_zoom);
}

f32 UIView::zoom() const noexcept
{
    return _zoom;
}

void UIView::zoomStep(int direction)
{
    //! From wherever the zoom is, so a value between rungs, or beyond the ladder, still steps to a neighbour.
    if (direction > 0)
    {
        const auto rung = std::ranges::find_if(_scaling.zoomSteps,
                                               [this](f32 step)
                                               {
                                                   return step > _zoom + _scaling.zoomEpsilon;
                                               });
        if (rung != _scaling.zoomSteps.end())
            setZoom(*rung);
    }
    else if (direction < 0)
    {
        const auto rung = std::ranges::find_if(_scaling.zoomSteps | std::views::reverse,
                                               [this](f32 step)
                                               {
                                                   return step < _zoom - _scaling.zoomEpsilon;
                                               });
        if (rung != _scaling.zoomSteps.rend())
            setZoom(*rung);
    }
}

void UIView::_syncPointer()
{
    if (!_mouse || INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive))
        return;

    const wma::WMAMousePosition position = _mouse->getCurrentPosition();
    const glm::vec2 current = glm::vec2{static_cast<f32>(position.x), static_cast<f32>(position.y)} / _contentScale;

    if (INK_FLAG_CHECK(_flags, UIViewFlags::PointerKnown) && current == _pointer)
        return;

    _pointer = current;
    INK_FLAG_SET(_flags, UIViewFlags::PointerKnown);
    _root.pointerMoved(_pointer);
}

// -----------------------------------------------------------------------------
// Frame
// -----------------------------------------------------------------------------

void UIView::setBottomInset(f32 pixels)
{
    _bottomInset = std::max(pixels, 0.0f);
}

void UIView::_syncSurface()
{
    const wma::WindowDetails &details = _renderer->getWindowDetails();

    glm::vec2 logical{static_cast<f32>(details.width), static_cast<f32>(details.height)};
    f32 ratio = 1.0f;
    f32 content = 1.0f;

    if (wma::IWindowManager *window = _renderer->getWindowManager())
    {
        const wma::FramebufferSize framebuffer = window->getFramebufferSize();

        if (const wma::WindowDetails *live = window->getWindowDetails())
            logical = {static_cast<f32>(live->width), static_cast<f32>(live->height)};

        if (framebuffer.valid() && logical.x > 0.0f)
        {
            /*
             * The framebuffer is what drawBatch() draws into; the window's
             * logical size is what the pointer reports in. Their ratio is the
             * device-pixel ratio, and taking it from the two the platform
             * actually gives us is more dependable than any scale setting.
             */
            ratio = static_cast<f32>(framebuffer.width) / logical.x;
        }

        /*
         * What the ratio cannot see: Android draws a phone's surface at the
         * window's own pixel count, so the display density is in neither size.
         * The window asks for it; the tree is laid out in units that much
         * larger than the window's, and drawn that much bigger.
         */
        content = std::clamp(window->getContentScale(), _scaling.minContentScale, _scaling.maxContentScale);
    }

    content *= _zoom;
    _contentScale = content;
    _root.setScale(ratio * content);
    const f32 covered = std::min(_bottomInset / ratio, logical.y * (1.0f - _scaling.minVisibleFraction));
    _root.resize({logical.x / content, (logical.y - covered) / content});
    if (auto *decoration = windowDecoration())
    {
        auto *window = _renderer->getWindowManager();
        const auto *details = window ? window->getWindowDetails() : nullptr;
        //! Without a native hit test nothing could move the window from the bar.
        const bool visible = details && INK_FLAG_CHECK(_flags, UIViewFlags::FrameHitTest) && window->isToplevel() &&
                             !details->fullscreen && window->getDecorationMode() == wma::DecorationMode::ClientSide;
        decoration->setVisibility(visible ? Visibility::Visible : Visibility::Collapsed);
        if (window)
            decoration->update(*window, _windowTitle);
    }
}

void UIView::render(f32 deltaSeconds)
{
    update(deltaSeconds);
    draw();
}

bool UIView::needsDraw() const noexcept
{
    return !INK_FLAG_CHECK(_flags, UIViewFlags::Drawn) || _root.needsPaint() || _renderer->needsFrame();
}

void UIView::draw()
{
    //! Rebuilt only when the tree re-recorded. An idle UI goes straight to
    //! submit() with the vertex buffers it already has.
    if (_root.paint(_list))
        _backend.build(_list, _root.scale());

    _backend.submit();
    INK_FLAG_SET(_flags, UIViewFlags::Drawn);
}

void UIView::update(f32 deltaSeconds)
{
    _syncSurface();
    bool minimized = false;
    if (_window)
    {
        wma::WindowFlags &flags = *_window->getWindowFlags();
        if (std::exchange(flags.textInputDismissed, false) && _root.capturesTextInput())
            _root.clearFocus();
        //! A minimized window keeps neither pointer nor keyboard, whether or not the platform says it lost focus:
        //! a caption button pressed to minimize must not come back hovered.
        minimized = flags.isMinimized();
        const bool focused = flags.isFocused() && !minimized;
        if (INK_FLAG_CHECK(_flags, UIViewFlags::WindowFocused) && !focused)
        {
            _root.cancelInput();
            INK_FLAG_CLEAR(_flags, UIViewFlags::TouchActive | UIViewFlags::PointerKnown);
        }
        focused ? INK_FLAG_SET(_flags, UIViewFlags::WindowFocused) : INK_FLAG_CLEAR(_flags, UIViewFlags::WindowFocused);
    }
    //! Nothing is under the pointer of a minimized window, wherever the listener last saw it. Restored, the
    //! position is synced again, since cancelInput() forgot it.
    if (!minimized)
        _syncPointer();

    if (_mouse && !INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive))
    {
        const wma::WMAMouseScroll scroll = _mouse->consumeScrollDelta();

        if (scroll.xOffset != 0.0 || scroll.yOffset != 0.0)
            _root.wheel({static_cast<f32>(scroll.xOffset), static_cast<f32>(scroll.yOffset)}, _pointer,
                        _window->getKeyboardListener().modifiers());
    }

    _root.update(deltaSeconds);

    // A finger has no pointer image, and a resize border from the window's hit test overrides this one.
    if (_mouse && !INK_FLAG_CHECK(_flags, UIViewFlags::TouchActive))
    {
        const wma::SystemCursor shape = _root.cursor();
        if (shape != _cursor)
        {
            _cursor = shape;
            _mouse->setSystemCursor(shape);
        }
    }

    if (_window && _window->isTextInputEnabled() != _root.capturesTextInput())
        _window->setTextInputEnabled(_root.capturesTextInput());
}

} // namespace aura3d::ui
