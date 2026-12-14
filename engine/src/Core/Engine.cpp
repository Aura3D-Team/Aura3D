#include "aura/Core/Engine.h"
#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/RendererFactory.h"

#include <exception>
#include <filesystem>
#include <optional>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5.h>
#endif

namespace aura3d
{

Engine::Engine(const std::string &configPath) : Engine(aura3d::AuraConfig{}, configPath)
{
}

Engine::Engine(const aura3d::AuraConfig &config) : Engine(config, std::string{})
{
}

Engine::Engine(const aura3d::AuraConfig &defaults, const std::string &configPath,
               aura3d::IRenderer::WindowFactory windowFactory)
    : _windowFactory(std::move(windowFactory))
{
    INK_CORE_LOGGER;
    INK_CORE_LOGGER->setName(APPLICATION_NAME);

    aura3d::AuraSettings::get()->configure(defaults, configPath);

    const aura3d::AuraSettings *config = aura3d::AuraSettings::get();
    _settingsWatches.push_back(config->bind(aura3d::setting::loggingLevel,
                                            [](const std::string &)
                                            {
                                                ink::LogManager::getInstance().setGlobalLevel(
                                                    aura3d::AuraSettings::get()->logLevel());
                                            }));
    if (config->get(aura3d::setting::loggingFile))
    {
        const std::string logsPath = config->get(aura3d::setting::pathLogs);
        std::error_code ec;
        std::filesystem::create_directories(logsPath, ec);
        ink::LogManager::getInstance().setLogToFile(logsPath + APPLICATION_NAME + ".log");
    }

    _jobs = std::make_unique<aura3d::JobSystem>(config->get(aura3d::setting::rendererCpuThreads));

    _configureWindow();
    _createRenderer();

    _createAudio();

    _createDebugMode();
}

Engine::~Engine()
{
    _settingsWatches.clear();

#ifdef AURA_ENABLE_DEBUG_MODE
    aura3d::installFrameObserver(nullptr);
    _debugMode.reset();
#endif

    _audio.reset();
}

const AuraSettings &Engine::settings() const noexcept
{
    return *AuraSettings::get();
}

void Engine::_configureWindow()
{
    const aura3d::AuraSettings *config = aura3d::AuraSettings::get();

    _windowDetails = {};
    _windowDetails.width = config->get(aura3d::setting::windowWidth);
    _windowDetails.height = config->get(aura3d::setting::windowHeight);
    _windowDetails.resizable = config->get(aura3d::setting::windowResizable);
    _windowDetails.fullscreen = config->get(aura3d::setting::windowFullscreen);
    _windowDetails.decorationMode = config->windowDecorations();
    _windowDetails.vsync = aura3d::VSyncModeSyncsToDisplay(config->presentMode());
    _windowDetails.targetFPS = _windowDetails.vsync ? 0 : config->get(aura3d::setting::presentFpsLimit);

#ifdef __EMSCRIPTEN__
    double cssWidth = 0.0, cssHeight = 0.0;
    if (emscripten_get_element_css_size("#canvas", &cssWidth, &cssHeight) == EMSCRIPTEN_RESULT_SUCCESS &&
        cssWidth > 0.0 && cssHeight > 0.0)
    {
        _windowDetails.width = static_cast<int>(cssWidth);
        _windowDetails.height = static_cast<int>(cssHeight);
    }
#endif
}

void Engine::_createRenderer()
{
    const aura3d::AuraSettings *config = aura3d::AuraSettings::get();

    const std::string defaultBackend = aura3d::RendererChoiceToString(aura3d::RendererFactory::defaultChoice());

    const std::string backendStr = config->get(aura3d::setting::rendererApi);

    aura3d::RendererChoice requested = aura3d::RendererFactory::defaultChoice();
    if (backendStr != "auto" && !aura3d::RendererChoiceFromString(backendStr, requested))
    {
        INK_WARN << "Unsupported renderer '" << backendStr << "'; falling back to " << defaultBackend;
        requested = aura3d::RendererFactory::defaultChoice();
    }

    _adoptRenderer(requested);

    //! Watched, not bound: each renderer _adoptRenderer() makes, switchBackend()'s too, starts from these already.
    _settingsWatches.push_back(config->watch(aura3d::setting::rendererGpuTiming,
                                             [this](bool enabled)
                                             {
                                                 //! None after a switchBackend() whose every fallback failed.
                                                 if (_renderer)
                                                     _renderer->setGpuTimingEnabled(enabled);
                                             }));
    _settingsWatches.push_back(
        config->watch(aura3d::setting::windowTitle,
                      [this](const std::string &)
                      {
                          //! windowTitle() puts the application's name in for an empty one.
                          wma::IWindowManager *window = _renderer ? _renderer->getWindowManager() : nullptr;
                          if (window)
                              window->setTitle(aura3d::AuraSettings::get()->windowTitle().c_str());
                      }));
}

void Engine::_createAudio()
{
    const aura3d::AuraSettings *config = aura3d::AuraSettings::get();

    wma::AudioDeviceConfig deviceConfig;
    deviceConfig.sampleRate = static_cast<u32>(config->get(aura3d::setting::audioSampleRate));
    deviceConfig.channelCount = static_cast<u16>(config->get(aura3d::setting::audioChannels));
    deviceConfig.framesPerBuffer = static_cast<u32>(config->get(aura3d::setting::audioBufferFrames));

    _audio = std::make_unique<aura3d::AudioEngine>(wma::openAudioDevice(deviceConfig, config->audioBackend()),
                                                   static_cast<u32>(config->get(aura3d::setting::audioMaxVoices)));

    _settingsWatches.push_back(config->bind(aura3d::setting::audioVolume,
                                            [this](double volume)
                                            {
                                                _audio->setMasterVolume(static_cast<f32>(volume));
                                            }));
}

void Engine::_createDebugMode()
{
#ifdef AURA_ENABLE_DEBUG_MODE
    _debugMode =
        std::make_unique<aura3d::DebugMode>(aura3d::DebugModeConfig::fromSettings(aura3d::AuraSettings::get()));

    _debugMode->attachRenderer(_renderer.get());

    aura3d::installFrameObserver(_debugMode.get());
#endif
}

void Engine::_adoptRenderer(aura3d::RendererChoice choice)
{
    //! Started before it replaces _renderer, so a failed start never leaves a half-built renderer adopted. One that is
    //! available but cannot start here (no GPU driver, no display) hands over to the next.
    std::unique_ptr<aura3d::IRenderer> renderer;
    for (;;)
    {
        try
        {
            renderer = aura3d::RendererFactory::create(choice, _windowDetails);
            renderer->setWindowFactory(_windowFactory);
            renderer->setGpuTimingEnabled(aura3d::AuraSettings::get()->get(aura3d::setting::rendererGpuTiming));
            renderer->initialize(aura3d::AuraSettings::get(), _jobs.get());
            break;
        }
        catch (const std::exception &error)
        {
            //! The factory may already have swapped the request for an available one; that is the one that failed.
            const aura3d::RendererChoice failed = aura3d::RendererFactory::resolve(choice);
            const std::optional<aura3d::RendererChoice> next = aura3d::RendererFactory::fallbackAfter(failed);
            if (!next)
                throw;
            INK_WARN << "Renderer '" << aura3d::RendererChoiceToString(failed) << "' failed to start (" << error.what()
                     << "); trying '" << aura3d::RendererChoiceToString(*next) << "'";
            renderer.reset();
            choice = *next;
        }
    }

    _renderer = std::move(renderer);
    _rendererChoice = _renderer->getBackendType();

    INK_INFO << "Backend: " << aura3d::RendererChoiceToString(_rendererChoice);
    //! The window actually opened: makeWindow() may have replaced the configured backend.
    if (const wma::IWindowManager *window = _renderer->getWindowManager())
        INK_INFO << "Window backend: " << aura3d::WindowBackendToString(window->getBackendType());

#ifdef AURA_ENABLE_DEBUG_MODE
    if (_debugMode)
        _debugMode->attachRenderer(_renderer.get());
#endif
}

void Engine::switchBackend(aura3d::RendererChoice choice)
{
    const aura3d::RendererChoice resolved = aura3d::RendererFactory::resolve(choice);

    if (resolved == _rendererChoice && _renderer)
    {
        INK_INFO << "switchBackend: already running on " << aura3d::RendererChoiceToString(resolved);
        return;
    }

    INK_INFO << "switchBackend: " << aura3d::RendererChoiceToString(_rendererChoice) << " -> "
             << aura3d::RendererChoiceToString(resolved);

#ifdef AURA_ENABLE_DEBUG_MODE
    if (_debugMode)
        _debugMode->attachRenderer(nullptr);
#endif

    if (_renderer)
    {
        _renderer->cleanup();
        _renderer.reset();
    }
    _configureWindow();

    _adoptRenderer(resolved);
}

} // namespace aura3d
