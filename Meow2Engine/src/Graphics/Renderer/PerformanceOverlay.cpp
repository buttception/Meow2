/// @file
/// @brief PerformanceOverlay: the numbers and their panel.

#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/GameUi/UiTextLayout.h>
#include <Meow2/Graphics/Renderer/PerformanceOverlay.h>

#include <algorithm>
#include <format>
#include <functional>
#include <numeric>

namespace Meow2::Renderer
{
namespace
{
constexpr float c_refreshMilliseconds = 250.0F; ///< How often the numbers change.
constexpr std::size_t c_graphFrames = 120;      ///< Bars in the graph.
constexpr std::size_t c_shownPasses = 6;        ///< The longest passes listed.
constexpr float c_smooth = 1000.0F / 60.0F;     ///< The graph's line: 60 frames a second.
constexpr float c_choppy = 1000.0F / 30.0F;     ///< The graph's top, and where bars turn red.

// Sizes at 100 % scaling, pixels.
constexpr float c_margin = 10.0F;  ///< From the picture's edges.
constexpr float c_padding = 10.0F; ///< Inside the panel.
constexpr float c_counterWidth = 150.0F;
constexpr float c_fullWidth = 270.0F;
constexpr float c_bigRow = 32.0F;
constexpr float c_row = 19.0F;
constexpr float c_gap = 7.0F; ///< Between groups of rows.
constexpr float c_graphHeight = 44.0F;
constexpr float c_bigText = 28.0F;
constexpr float c_text = 15.0F;

constexpr Math::Color c_panel{.r = 0.004F, .g = 0.004F, .b = 0.006F, .a = 0.88F};
constexpr Math::Color c_bright{.r = 0.95F, .g = 0.95F, .b = 0.97F, .a = 1.0F};
constexpr Math::Color c_dim{.r = 0.55F, .g = 0.55F, .b = 0.58F, .a = 1.0F};
constexpr Math::Color c_green{.r = 0.13F, .g = 0.75F, .b = 0.22F, .a = 1.0F};
constexpr Math::Color c_amber{.r = 1.0F, .g = 0.5F, .b = 0.03F, .a = 1.0F};
constexpr Math::Color c_red{.r = 1.0F, .g = 0.06F, .b = 0.08F, .a = 1.0F};

/// @brief Green at 60 frames a second, amber below, red under 30. A little slack: a display runs at 59.94 Hz.
Math::Color colorOf(float milliseconds)
{
    constexpr float c_slack = 1.06F;
    if (milliseconds <= c_smooth * c_slack)
    {
        return c_green;
    }
    return milliseconds <= c_choppy * c_slack ? c_amber : c_red;
}

/// @brief Bytes as megabytes or gigabytes.
std::string bytesText(std::uint64_t bytes)
{
    constexpr double c_mega = 1024.0 * 1024.0;
    const double megabytes = static_cast<double>(bytes) / c_mega;
    return megabytes >= 1024.0 ? std::format("{:.1f} GB", megabytes / 1024.0) : std::format("{:.0f} MB", megabytes);
}

/// @brief A time, or a dash when it wasn't measured.
std::string millisecondsText(float milliseconds)
{
    return milliseconds > 0.0F ? std::format("{:.2f} ms", milliseconds) : std::string{"-"};
}

/// @brief Adds rows of a panel from top to bottom.
/// @par Thread safety
/// Not thread-safe.
class PanelWriter
{
public:
    /// @brief Starts at the top of a panel.
    /// @param font   The font.
    /// @param screen The picture; nothing is drawn outside it.
    /// @param panel  The panel.
    /// @param scale  Pixels per unit of the sizes above.
    /// @param out    Where the quads go.
    PanelWriter(const GameUi::UiFont& font, const GameUi::UiBox& screen, const GameUi::UiBox& panel, float scale,
                std::vector<GameUi::UiQuad>& out)
        : m_font(font)
        , m_screen(screen)
        , m_scale(scale)
        , m_left(panel.x + (c_padding * scale))
        , m_width(panel.width - (2.0F * c_padding * scale))
        , m_y(panel.y + (c_padding * scale))
        , m_out(out)
    {
        box(panel, c_panel);
    }

    /// @brief A plain rectangle.
    void box(const GameUi::UiBox& where, const Math::Color& color)
    {
        m_out.push_back(
            GameUi::UiQuad{.box = where, .color = color, .kind = GameUi::UiQuadKind::Solid, .clip = m_screen});
    }

    /// @brief A row with a text at each end.
    void row(std::string_view left, const Math::Color& leftColor, std::string_view right, const Math::Color& rightColor,
             float height = c_row, float size = c_text)
    {
        // The left text stops where the right one starts, so a long name doesn't run into its number.
        const float taken = right.empty() ? 0.0F : text(right, rightColor, size, height, GameUi::UiAlignX::Right, 0.0F);
        text(left, leftColor, size, height, GameUi::UiAlignX::Left, taken);
        m_y += height * m_scale;
    }

    /// @brief Room between groups.
    void gap()
    {
        m_y += c_gap * m_scale;
    }

    /// @brief The frame times as bars, with a line at 60 frames a second.
    /// @param times Oldest first; fewer than c_graphFrames leave room on the left.
    void graph(std::span<const float> times)
    {
        const float height = c_graphHeight * m_scale;
        const float bar = m_width / static_cast<float>(c_graphFrames);
        float x = m_left + (bar * static_cast<float>(c_graphFrames - times.size()));
        for (const float time : times)
        {
            const float tall = std::clamp(time / c_choppy, 0.02F, 1.0F) * height;
            box({.x = x, .y = m_y + height - tall, .width = bar, .height = tall}, colorOf(time));
            x += bar;
        }
        box({.x = m_left, .y = m_y + (height * (1.0F - (c_smooth / c_choppy))), .width = m_width, .height = m_scale},
            {.r = 1.0F, .g = 1.0F, .b = 1.0F, .a = 0.35F});
        m_y += height;
    }

private:
    /// @brief One line of text in the row at m_y.
    /// @param room How much of the row's right end is taken, pixels: letters that would reach into it aren't drawn.
    /// @return Its width, pixels.
    float text(std::string_view words, const Math::Color& color, float size, float height, GameUi::UiAlignX align,
               float room)
    {
        const float pixels = size * m_scale;
        GameUi::layoutText(*m_font.data, words,
                           {.size = pixels,
                            .boxWidth = m_width,
                            .boxHeight = height * m_scale,
                            .alignX = align,
                            .alignY = GameUi::UiAlignY::Middle,
                            .wrap = false},
                           m_layout);
        for (const GameUi::UiGlyphQuad& glyph : m_layout.glyphs)
        {
            if (room > 0.0F && glyph.x + glyph.width > m_width - room - (c_text * 0.5F * m_scale))
            {
                break;
            }
            m_out.push_back(GameUi::UiQuad{
                .box = {.x = m_left + glyph.x, .y = m_y + glyph.y, .width = glyph.width, .height = glyph.height},
                .uv0 = {glyph.u0, glyph.v0},
                .uv1 = {glyph.u1, glyph.v1},
                .color = color,
                .texture = m_font.heapIndex,
                .kind = GameUi::UiQuadKind::Text,
                .distanceScale = GameUi::textDistanceScale(*m_font.data, pixels),
                .clip = m_screen});
        }
        return m_layout.width;
    }

    const GameUi::UiFont& m_font;
    GameUi::UiBox m_screen;
    float m_scale;
    float m_left;  ///< Where rows start, pixels.
    float m_width; ///< How wide they are.
    float m_y;     ///< The next row's top.
    std::vector<GameUi::UiQuad>& m_out;
    GameUi::UiTextLayout m_layout; ///< Kept for its memory.
};
} // namespace

std::string_view overlayModeName(OverlayMode mode)
{
    switch (mode)
    {
        case OverlayMode::Off:
            return "off";
        case OverlayMode::Counter:
            return "counter";
        case OverlayMode::Full:
            return "full";
    }
    return "off";
}

std::optional<OverlayMode> overlayModeFromName(std::string_view name)
{
    for (const OverlayMode mode : c_overlayModes)
    {
        if (overlayModeName(mode) == name)
        {
            return mode;
        }
    }
    return std::nullopt;
}

OverlayMode nextOverlayMode(OverlayMode mode)
{
    return c_overlayModes.at((static_cast<std::size_t>(mode) + 1) % c_overlayModes.size());
}

void PerformanceOverlay::setMode(OverlayMode mode)
{
    if (m_mode == OverlayMode::Off || mode == OverlayMode::Off)
    {
        const OverlayMode keep = mode;
        *this = PerformanceOverlay{}; // frames from before it was turned off say nothing about now
        m_mode = keep;
        return;
    }
    m_mode = mode;
}

void PerformanceOverlay::update(Rhi::IRhiDevice& device, float frameMilliseconds, float workMilliseconds,
                                const OverlayScene& scene)
{
    device.setGpuTiming(m_mode == OverlayMode::Full);
    if (m_mode == OverlayMode::Off)
    {
        return;
    }
    if (m_mode == OverlayMode::Full)
    {
        m_scene = scene;
        m_gpu = device.adapter().name;
        m_backend = device.backend() == Rhi::RhiBackend::D3D12 ? "D3D12" : "Vulkan";
        m_memory = device.memoryStats();
        m_cpuMemory = Memory::c_memoryTrackingAvailable ? Memory::globalTracker().totalStats().currentBytes : 0;
    }
    const Rhi::FrameTimings timings = device.frameTimings();
    addFrame({.frameMilliseconds = frameMilliseconds,
              .cpuMilliseconds = std::max(workMilliseconds - timings.waitMilliseconds, 0.0F),
              .gpuMilliseconds = timings.gpuMilliseconds,
              .passes = timings.passes});
}

void PerformanceOverlay::addFrame(const OverlayFrame& frame)
{
    m_times.at(m_next) = frame.frameMilliseconds;
    m_next = (m_next + 1) % c_keptFrames;
    m_count = std::min(m_count + 1, c_keptFrames);
    ++m_frames;
    m_frameSum += frame.frameMilliseconds;
    m_cpuSum += frame.cpuMilliseconds;
    if (frame.gpuMilliseconds > 0.0F)
    {
        ++m_timedFrames;
        m_gpuSum += frame.gpuMilliseconds;
        for (const Rhi::GpuPassTime& pass : frame.passes)
        {
            if (pass.depth > 0)
            {
                continue; // in its pass's time already
            }
            const auto found = std::ranges::find(m_passes, pass.name, &PassSum::name);
            if (found != m_passes.end())
            {
                found->total += pass.milliseconds; // the same pass of another viewport adds to it
            }
            else
            {
                m_passes.push_back({.name = pass.name, .total = pass.milliseconds});
            }
        }
    }
    if (m_count == 1 || m_frameSum >= c_refreshMilliseconds) // the first frame shows at once
    {
        refresh();
    }
}

void PerformanceOverlay::refresh()
{
    const auto frames = static_cast<float>(m_frames);
    m_figures.frameMilliseconds = m_frameSum / frames;
    m_figures.framesPerSecond = m_frameSum > 0.0F ? 1000.0F * frames / m_frameSum : 0.0F;
    m_figures.cpuMilliseconds = m_cpuSum / frames;
    m_figures.gpuMilliseconds = 0.0F;
    m_figures.passes.clear();
    if (m_timedFrames > 0)
    {
        const auto timed = static_cast<float>(m_timedFrames);
        m_figures.gpuMilliseconds = m_gpuSum / timed;
        for (const PassSum& pass : m_passes)
        {
            m_figures.passes.push_back({.name = pass.name, .milliseconds = pass.total / timed, .depth = 0});
        }
        std::ranges::stable_sort(m_figures.passes, std::ranges::greater{}, &Rhi::GpuPassTime::milliseconds);
    }
    // The slowest 1 %: an average frame hides stutter, and the single worst one is often a fluke.
    std::vector<float> times{m_times.begin(), m_times.begin() + static_cast<std::ptrdiff_t>(m_count)};
    const std::size_t slow = std::max<std::size_t>(m_count / 100, 1);
    const auto end = times.begin() + static_cast<std::ptrdiff_t>(slow);
    std::ranges::partial_sort(times, end, std::ranges::greater{});
    m_figures.slowMilliseconds = std::accumulate(times.begin(), end, 0.0F) / static_cast<float>(slow);

    m_frames = 0;
    m_timedFrames = 0;
    m_frameSum = 0.0F;
    m_cpuSum = 0.0F;
    m_gpuSum = 0.0F;
    m_passes.clear();
}

void PerformanceOverlay::build(const GameUi::UiFont& font, std::uint32_t width, std::uint32_t height, float scale,
                               OverlayCorner corner, std::vector<GameUi::UiQuad>& out) const
{
    if (m_mode == OverlayMode::Off || font.data == nullptr || width == 0 || height == 0)
    {
        return;
    }
    const GameUi::UiBox screen{
        .x = 0.0F, .y = 0.0F, .width = static_cast<float>(width), .height = static_cast<float>(height)};
    const bool full = m_mode == OverlayMode::Full;
    const std::size_t passes = std::min(m_figures.passes.size(), c_shownPasses);
    const bool cpuMemory = m_cpuMemory > 0;
    // The rows below, counted: the panel is drawn first, under them.
    float panelHeight = (2.0F * c_padding) + c_bigRow;
    if (full)
    {
        const std::size_t rows = 3 + passes + (cpuMemory ? 2 : 1) + 3;
        panelHeight += c_graphHeight + (c_row * static_cast<float>(rows)) + (c_gap * (passes > 0 ? 5.0F : 4.0F));
    }
    const float panelWidth = full ? c_fullWidth : c_counterWidth;
    const float fitting = std::min(
        {scale, screen.width / (panelWidth + (2.0F * c_margin)), screen.height / (panelHeight + (2.0F * c_margin))});
    const GameUi::UiBox panel{.x = corner == OverlayCorner::Left ? c_margin * fitting
                                                                 : screen.width - ((panelWidth + c_margin) * fitting),
                              .y = c_margin * fitting,
                              .width = panelWidth * fitting,
                              .height = panelHeight * fitting};
    PanelWriter writer{font, screen, panel, fitting, out};

    writer.row(std::format("{:.0f} fps", m_figures.framesPerSecond), colorOf(m_figures.frameMilliseconds),
               full ? std::string{} : std::format("{:.1f} ms", m_figures.frameMilliseconds), c_dim, c_bigRow,
               full ? c_bigText : c_bigText * 0.8F);
    if (!full)
    {
        return;
    }
    // The newest frames, oldest first.
    std::vector<float> times(std::min(m_count, c_graphFrames));
    for (std::size_t i = 0; i < times.size(); ++i)
    {
        times[i] = m_times.at((m_next + c_keptFrames - times.size() + i) % c_keptFrames);
    }
    writer.graph(times);
    writer.gap();
    writer.row("Frame", c_dim,
               std::format("{:.2f} ms, slowest 1% {:.1f}", m_figures.frameMilliseconds, m_figures.slowMilliseconds),
               c_bright);
    writer.row("CPU", c_dim, millisecondsText(m_figures.cpuMilliseconds), c_bright);
    writer.row("GPU", c_dim, millisecondsText(m_figures.gpuMilliseconds), c_bright);
    writer.gap();
    for (const Rhi::GpuPassTime& pass : std::span{m_figures.passes}.first(passes))
    {
        writer.row(pass.name, c_dim, millisecondsText(pass.milliseconds), c_bright);
    }
    if (passes > 0)
    {
        writer.gap();
    }
    writer.row("GPU memory", c_dim,
               m_memory.budgetBytes > 0
                   ? std::format("{} of {}", bytesText(m_memory.usedBytes), bytesText(m_memory.budgetBytes))
                   : bytesText(m_memory.usedBytes),
               c_bright);
    if (cpuMemory)
    {
        writer.row("Engine memory", c_dim, bytesText(m_cpuMemory), c_bright);
    }
    writer.gap();
    writer.row("Scene", c_dim,
               std::format("{} objects, {} lights, {} textures", m_scene.objects, m_scene.lights, m_scene.textures),
               c_bright);
    writer.row("Picture", c_dim, std::format("{} x {}, {}", m_scene.width, m_scene.height, m_backend), c_bright);
    writer.row(m_gpu, c_dim, {}, c_dim);
}
} // namespace Meow2::Renderer
