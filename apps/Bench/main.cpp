// Port of Redixel's tools/fps-bench to Aura3D: same scene, tiers, schedule, timing windows and statistics,
// and the same JSON report, so the two engines are measured against one standard.
#include "aura/Core/DebugMode/AllocationTracker.h"
#include "aura/Core/Engine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <malloc.h>
#endif

using namespace aura3d;
using Clock = std::chrono::steady_clock;

// Debug-mode builds count through the engine's own hooks; otherwise these feed the same tracker. Not under a sanitizer,
// which replaces operator new and delete itself: ours would free with free() what a library allocated through its
// operator new. https://github.com/google/sanitizers/wiki/AddressSanitizerAllocatorMismatch
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define AURA_BENCH_COUNTS_ALLOCATIONS 0
#else
#define AURA_BENCH_COUNTS_ALLOCATIONS 1
#endif

#if !defined(AURA_ENABLE_DEBUG_MODE) && AURA_BENCH_COUNTS_ALLOCATIONS
namespace
{
void *allocate(std::size_t n)
{
    AllocationTracker::get().recordAllocation(n);
    return std::malloc(n ? n : 1);
}

void *allocateAligned(std::size_t n, std::align_val_t a)
{
    AllocationTracker::get().recordAllocation(n);
    const auto al = static_cast<std::size_t>(a);
#ifdef _WIN32
    return _aligned_malloc(n ? n : 1, al);
#else
    return std::aligned_alloc(al, (n + al - 1) / al * al);
#endif
}

void freeAligned(void *p)
{
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}
} // namespace

void *operator new(std::size_t n)
{
    if (void *p = allocate(n))
        return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n)
{
    return operator new(n);
}
void *operator new(std::size_t n, std::align_val_t a)
{
    if (void *p = allocateAligned(n, a))
        return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n, std::align_val_t a)
{
    return operator new(n, a);
}
void operator delete(void *p) noexcept
{
    std::free(p);
}
void operator delete[](void *p) noexcept
{
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept
{
    std::free(p);
}
void operator delete[](void *p, std::size_t) noexcept
{
    std::free(p);
}
void operator delete(void *p, std::align_val_t) noexcept
{
    freeAligned(p);
}
void operator delete[](void *p, std::align_val_t) noexcept
{
    freeAligned(p);
}
void operator delete(void *p, std::size_t, std::align_val_t) noexcept
{
    freeAligned(p);
}
void operator delete[](void *p, std::size_t, std::align_val_t) noexcept
{
    freeAligned(p);
}
#endif

namespace
{
constexpr double kWarmupS = 0.5;
constexpr int kWarmupFrames = 30;
constexpr double kMeasureS = 2.0;
constexpr int kRounds = 3;
constexpr std::size_t kSampleCapacity = std::size_t{1} << 17U;

struct Tier
{
    int quads;
    const char *scene;
};
constexpr std::array<Tier, 5> kTiers{
    {{100, "100 quads"}, {500, "500 quads"}, {2000, "2000 quads"}, {5000, "5000 quads"}, {8000, "8000 quads"}}};

struct Sample
{
    double avgFps, avgFrameMs, p95Ms, p99Ms, low1Fps, frames, allocsPerFrame, bytesPerFrame, recordMs;
};

double round2(double v)
{
    return std::round(v * 100.0) / 100.0;
}
double round3(double v)
{
    return std::round(v * 1000.0) / 1000.0;
}

double low1pctFps(const std::vector<double> &samples)
{
    std::vector<double> sorted(samples);
    std::sort(sorted.begin(), sorted.end(), std::greater<>());
    const std::size_t n = (samples.size() + 99) / 100;
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i)
        sum += sorted[i];
    return static_cast<double>(n) / sum;
}

double percentileMs(const std::vector<double> &samples, double p)
{
    std::vector<double> sorted(samples);
    std::sort(sorted.begin(), sorted.end());
    const auto idx = static_cast<std::size_t>(std::llround((static_cast<double>(sorted.size()) - 1.0) * p));
    return sorted[idx] * 1000.0;
}

double median(std::vector<double> v)
{
    std::sort(v.begin(), v.end());
    const std::size_t mid = v.size() / 2;
    return v.size() % 2 == 0 ? (v[mid - 1] + v[mid]) / 2.0 : v[mid];
}
} // namespace

int main(int argc, char **argv)
{
    const std::string outPath = argc > 1 ? argv[1] : "benchmark_result.json";
    std::vector<std::size_t> schedule;
    const char *only = std::getenv("FPS_BENCH_QUADS");
    const long onlyQuads = only ? std::strtol(only, nullptr, 10) : 0;
    for (int r = 0; r < kRounds; ++r)
        for (std::size_t t = 0; t < kTiers.size(); ++t)
            if (!only || kTiers[t].quads == onlyQuads)
                schedule.push_back(t);
    if (schedule.empty())
    {
        std::fprintf(stderr, "FPS_BENCH_QUADS=%s is not a tier (100, 500, 2000, 5000, 8000)\n", only);
        return 1;
    }

    AuraConfig config;
    config.set(setting::rendererApi, std::string{"vulkan"})
        .set(setting::windowWidth, 1280)
        .set(setting::windowHeight, 720)
        .set(setting::windowTitle, std::string{"aura-fps-bench"})
        .set(setting::presentMode, VSyncMode::Uncapped)
        .set(setting::presentFpsLimit, 0)
        .set(setting::audioBackend, wma::AudioBackend::Null)
        .set(setting::loggingLevel, ink::LogLevel::INFO);
    // AURA_BENCH_API=webgpu|software measures drawQuads()'s other paths.
    if (const char *api = std::getenv("AURA_BENCH_API"))
        config.set(setting::rendererApi, std::string{api});
    //! AURA_BENCH_PATH=expanded draws through IRenderer's drawBatch() fallback instead of the backend's instanced
    //! quads, to measure what the instanced path saves.
    const char *path = std::getenv("AURA_BENCH_PATH");
    const bool expanded = path && std::string_view{path} == "expanded";
    wma::WindowBackend backend{};
    if (const char *window = std::getenv("AURA_BENCH_WINDOW"); window && WindowBackendFromString(window, backend))
        config.set(setting::windowBackend, backend);

    Engine engine(config);
    IRenderer &renderer = engine.renderer();
    renderer.setClearColor(0.05f, 0.05f, 0.08f);

    std::vector<std::vector<Sample>> collected(kTiers.size());
    std::vector<double> samples;
    samples.reserve(kSampleCapacity);
    std::size_t step = 0;
    bool stepStarted = false;
    Clock::time_point stepStart{}, last = Clock::now();
    int warmupFrames = 0;
    double measured = 0.0;
    //! Time from the open pass to its end: filling the quads and recording them. Unlike the frame time it leaves out
    //! acquiring and presenting, which a slow present path (a virtual display, a compositor) can dominate.
    double recorded = 0.0;
    AllocationStats allocStart{};

    renderer.run(
        [&]
        {
            if (step >= schedule.size())
                return;
            const int quads = kTiers[schedule[step]].quads;
            constexpr int kCols = 80;
            constexpr float kCell = 16.0f;
            if (!renderer.beginRenderPass())
            {
                //! Nothing was drawn (hidden window, swapchain rebuild): the round starts over.
                samples.clear();
                measured = 0.0;
                recorded = 0.0;
                stepStarted = false;
                warmupFrames = 0;
                last = Clock::now();
                return;
            }
            const Clock::time_point recordStart = Clock::now();
            //! Written straight into the renderer's ring, as Redixel's draw_rect fills its queue.
            const u32 color = gfx::packColor({0.9f, 0.4f, 0.2f, 1.0f});
            const u32 size = gfx::packSize(glm::vec2{kCell - 2.0f});
            const std::span<gfx::Quad> out = expanded
                                                 ? renderer.IRenderer::allocateQuads(static_cast<std::size_t>(quads))
                                                 : renderer.allocateQuads(static_cast<std::size_t>(quads));
            for (int i = 0; i < quads; ++i)
            {
                const int col = i % kCols;
                const int row = i / kCols;
                out[static_cast<std::size_t>(i)] = {
                    {static_cast<float>(col) * kCell, static_cast<float>(row) * kCell}, size, color};
            }
            if (expanded)
                renderer.IRenderer::drawQuads(out, {});
            else
                renderer.drawQuads(out, {});
            renderer.endRenderPass();
            const double recordS = std::chrono::duration<double>(Clock::now() - recordStart).count();

            const Clock::time_point now = Clock::now();
            const double delta = std::chrono::duration<double>(now - last).count();
            last = now;

            if (!stepStarted)
            {
                stepStart = now;
                stepStarted = true;
            }
            if (std::chrono::duration<double>(now - stepStart).count() < kWarmupS || warmupFrames < kWarmupFrames)
                ++warmupFrames;
            else
            {
                if (samples.empty())
                    allocStart = AllocationTracker::get().snapshot();
                samples.push_back(delta);
                measured += delta;
                recorded += recordS;
                if (measured >= kMeasureS)
                {
                    const double frames = static_cast<double>(samples.size());
                    const AllocationStats allocs = AllocationTracker::get().snapshot();
                    collected[schedule[step]].push_back(
                        {frames / measured, measured / frames * 1000.0, percentileMs(samples, 0.95),
                         percentileMs(samples, 0.99), low1pctFps(samples), frames,
                         static_cast<double>(allocs.allocationCount - allocStart.allocationCount) / frames,
                         static_cast<double>(allocs.totalAllocatedBytes - allocStart.totalAllocatedBytes) / frames,
                         recorded / frames * 1000.0});
                    samples.clear();
                    measured = 0.0;
                    recorded = 0.0;
                    stepStarted = false;
                    warmupFrames = 0;
                    if (++step >= schedule.size())
                    {
                        renderer.getWindowManager()->close();
                        return;
                    }
                }
            }
        });

    std::FILE *f = std::fopen(outPath.c_str(), "w");
    if (!f)
        return 1;
    std::fprintf(f,
                 "{\n  \"rounds\": %d,\n  \"warmup_ms\": 500,\n  \"warmup_frames\": %d,\n  \"measure_ms\": 2000,\n"
                 "  \"tiers\": [\n",
                 kRounds, kWarmupFrames);
    bool first = true;
    for (std::size_t t = 0; t < kTiers.size(); ++t)
    {
        const auto &s = collected[t];
        if (s.empty())
            continue;
        const auto field = [&](double Sample::*m)
        {
            std::vector<double> v;
            for (const Sample &x : s)
                v.push_back(x.*m);
            return median(v);
        };
        double lo = std::numeric_limits<double>::infinity(), hi = -lo;
        for (const Sample &x : s)
            lo = std::min(lo, x.avgFps), hi = std::max(hi, x.avgFps);
        const double med = field(&Sample::avgFps);
        std::fprintf(f,
                     "%s    {\"scene\": \"%s\", \"rounds\": %zu, \"median_fps\": \"%.2f\", \"fps_min\": \"%.2f\", "
                     "\"fps_max\": \"%.2f\", \"spread_pct\": \"%.1f\", \"median_low_1pct_fps\": \"%.2f\", "
                     "\"median_frame_ms\": \"%.3f\", \"median_p95_frame_ms\": \"%.3f\", \"median_p99_frame_ms\": "
                     "\"%.3f\", \"median_frames\": %.1f, \"allocs_per_frame\": \"%.2f\", \"bytes_per_frame\": "
                     "\"%.2f\", \"median_record_ms\": \"%.3f\"}",
                     first ? "" : ",\n", kTiers[t].scene, s.size(), round2(med), round2(lo), round2(hi),
                     (hi - lo) / med * 100.0, round2(field(&Sample::low1Fps)), round3(field(&Sample::avgFrameMs)),
                     round3(field(&Sample::p95Ms)), round3(field(&Sample::p99Ms)), field(&Sample::frames),
                     round2(field(&Sample::allocsPerFrame)), round2(field(&Sample::bytesPerFrame)),
                     round3(field(&Sample::recordMs)));
        first = false;
        std::printf("%s: %.2f fps median (range %.2f-%.2f, 1%% low %.2f), %.3f ms recording\n", kTiers[t].scene, med,
                    lo, hi, field(&Sample::low1Fps), field(&Sample::recordMs));
    }
    std::fprintf(f, "\n  ]\n}\n");
    std::fclose(f);
    return 0;
}
