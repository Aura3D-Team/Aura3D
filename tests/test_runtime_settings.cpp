/**
 * @file test_runtime_settings.cpp
 * @brief The settings an engine applies while it runs, through the subsystems that own them.
 *
 * A real Engine on the software backend, so the window is a real X11 one whose title the server reports back. It opens
 * a window, so it runs only against AURA_TEST_DISPLAY (Xvfb) and reports skipped without one.
 */
#include <cstdio>
#include <cstdlib>
#include <string>

#include "aura/Core/Engine.h"
#include "aura/UI/UI.hpp"

#include "TestUtils.h"
#include "XlibWindow.h"

using namespace aura3d;

namespace
{

constexpr int kSkipped = 77;

} // namespace

int main()
{
    const char *display = std::getenv("AURA_TEST_DISPLAY");
    if (!display || !wma::isBackendAvailable(wma::WindowBackend::X11))
    {
        std::puts("[SKIP] runtime settings: needs AURA_TEST_DISPLAY (a disposable X server) and the X11 backend");
        return kSkipped;
    }
    setenv("DISPLAY", display, 1);

    AuraConfig config;
    config.set(setting::rendererApi, std::string{"software"})
        .set(setting::windowWidth, 160)
        .set(setting::windowHeight, 120)
        .set(setting::windowBackend, wma::WindowBackend::X11)
        .set(setting::windowTitle, std::string{"Before"})
        .set(setting::rendererGpuTiming, false)
        .set(setting::audioBackend, wma::AudioBackend::Null)
        .set(setting::loggingLevel, ink::LogLevel::ERROR);
    Engine engine(config);
    IRenderer &renderer = engine.renderer();
    wma::IWindowManager &window = *renderer.getWindowManager();
    const test::xlib::Window x11{window.getNativeDisplayHandle(), window.getWindowInstance()};
    //! No title of its own: it shows window.title, and follows it.
    ui::UIView view(renderer);

    AuraSettings &settings = *AuraSettings::get();

    AURA_CHECK(settings.set(setting::audioVolume, 0.25) && engine.audio().masterVolume() == 0.25f,
               "audio.volume sets the master volume");

    AURA_CHECK(settings.set(setting::rendererGpuTiming, true) && renderer.gpuTimingEnabled(),
               "renderer.gpu_timing turns GPU timing on");

    x11.sync();
    AURA_CHECK(x11.title() == "Before", "the window opens with window.title");
    AURA_CHECK(settings.set(setting::windowTitle, std::string{"After"}), "window.title is taken");
    x11.sync();
    AURA_CHECK(x11.title() == "After", "and renames the window");
    view.update(0.0f);
    AURA_CHECK(view.windowTitle() == "After", "a UIView with no title of its own follows it");

    view.setWindowTitle("Mine");
    settings.set(setting::windowTitle, std::string{"Later"});
    view.update(0.0f);
    AURA_CHECK(view.windowTitle() == "Mine", "one given a title keeps it");

    AURA_CHECK(!INK_CORE_LOGGER->isEnabled(ink::LogLevel::INFO), "logging starts at error");
    AURA_CHECK(settings.set(setting::loggingLevel, std::string{"info"}) &&
                   INK_CORE_LOGGER->isEnabled(ink::LogLevel::INFO),
               "logging.level lowers it");

    settings.clearRuntime();
    x11.sync();
    AURA_CHECK(engine.audio().masterVolume() == 1.0f && !renderer.gpuTimingEnabled() && x11.title() == "Before",
               "clearing the runtime changes applies the sources' values again");

    return test::failureCount() == 0 ? 0 : 1;
}
