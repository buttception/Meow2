#pragma once

/// @file
/// @brief PerformanceOverlay: frames per second and where a frame's time goes, drawn over the finished picture of the
///        editor, Meow2Renderer and the player.

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/Graphics/Rhi/IRhiDevice.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Renderer
{
/// @brief How much the overlay shows.
enum class OverlayMode : std::uint8_t
{
    Off,     ///< Nothing.
    Counter, ///< Frames per second and the frame time, in a corner.
    Full,    ///< Also a graph, CPU and GPU time, the longest passes, memory, and what's drawn.
};

/// @brief Which of the picture's upper corners it's in.
enum class OverlayCorner : std::uint8_t
{
    Left, ///< Top left: the editor (whose orientation gizmo is top right) and the player.
    Right ///< Top right: Meow2Renderer, whose windows are docked on the left.
};

/// @brief Every mode, in the order nextOverlayMode() goes through them.
inline constexpr std::array<OverlayMode, 3> c_overlayModes{OverlayMode::Off, OverlayMode::Counter, OverlayMode::Full};

/// @brief A mode's name in settings and commands.
/// @param mode The mode.
/// @return `off`, `counter` or `full`.
[[nodiscard]] std::string_view overlayModeName(OverlayMode mode);

/// @brief The mode of a name.
/// @param name `off`, `counter` or `full`.
/// @return The mode, or nothing for another name.
[[nodiscard]] std::optional<OverlayMode> overlayModeFromName(std::string_view name);

/// @brief What F3 switches to.
/// @param mode The mode now.
/// @return The one after it; off after the last.
[[nodiscard]] OverlayMode nextOverlayMode(OverlayMode mode);

/// @brief One frame, for PerformanceOverlay::addFrame(). Plain data.
struct OverlayFrame
{
    float frameMilliseconds = 0.0F;             ///< From the frame before to this one.
    float cpuMilliseconds = 0.0F;               ///< What the main thread worked in it, waiting not counted.
    float gpuMilliseconds = 0.0F;               ///< What the GPU worked; 0 when it wasn't timed.
    std::span<const Rhi::GpuPassTime> passes{}; ///< The GPU's passes; parts of passes are ignored.
};

/// @brief The numbers the overlay shows. Plain data.
struct OverlayFigures
{
    float framesPerSecond = 0.0F;           ///< Over the last quarter of a second.
    float frameMilliseconds = 0.0F;         ///< The same, per frame.
    float slowMilliseconds = 0.0F;          ///< The average of the slowest 1 % of the kept frames (at least one).
    float cpuMilliseconds = 0.0F;           ///< The main thread's work, over the last quarter of a second.
    float gpuMilliseconds = 0.0F;           ///< The GPU's, over the frames that were timed; 0 without any.
    std::vector<Rhi::GpuPassTime> passes{}; ///< Each pass's average, the longest first.
};

/// @brief What's in the picture, for PerformanceOverlay::update(). Plain data.
struct OverlayScene
{
    std::uint32_t width = 0;    ///< The picture's width, pixels.
    std::uint32_t height = 0;   ///< Its height.
    std::uint32_t objects = 0;  ///< Instances in the scene.
    std::uint32_t lights = 0;   ///< Point and spot lights that are on.
    std::uint32_t textures = 0; ///< Textures on the GPU.
};

/// @brief The performance overlay of games: each app feeds it frames, and draws its quads with UiPass after everything
///        else.
///
/// The numbers change four times a second, averaged in between, because digits that change every frame can't be read;
/// the graph moves with every frame. Off, it keeps nothing and the GPU isn't timed.
/// @par Thread safety
/// Not thread-safe.
class PerformanceOverlay
{
public:
    /// @brief How many frames the slowest 1 % is taken from.
    static constexpr std::size_t c_keptFrames = 1000;

    /// @brief How much is shown.
    /// @return The mode.
    [[nodiscard]] OverlayMode mode() const
    {
        return m_mode;
    }

    /// @brief Changes how much is shown. Turned on, it starts measuring afresh.
    /// @param mode The mode.
    void setMode(OverlayMode mode);

    /// @brief Once a frame: times the GPU's passes when they're shown, and takes the frame's numbers.
    /// @param device           The device (another one after a backend switch is fine).
    /// @param frameMilliseconds From the frame before to this one.
    /// @param workMilliseconds What the app's last turn of its loop took, waiting included: the device knows how much
    ///                         of it was waiting.
    /// @param scene            What's in the picture.
    void update(Rhi::IRhiDevice& device, float frameMilliseconds, float workMilliseconds, const OverlayScene& scene);

    /// @brief Takes a frame's numbers; update() without a device.
    /// @param frame The frame.
    void addFrame(const OverlayFrame& frame);

    /// @brief The numbers as they're shown.
    /// @return Them; zeros before the first frame.
    [[nodiscard]] const OverlayFigures& figures() const
    {
        return m_figures;
    }

    /// @brief The overlay as quads in a corner of the picture.
    /// @param[in] font    The font.
    /// @param[in] width   The picture's width, pixels.
    /// @param[in] height  Its height.
    /// @param[in] scale   The display's scale (1.5 at 150 %). Made smaller when the panel wouldn't fit.
    /// @param[in] corner  Which corner.
    /// @param[in,out] out Where they're added, after what's there. Nothing when it's off.
    void build(const GameUi::UiFont& font, std::uint32_t width, std::uint32_t height, float scale, OverlayCorner corner,
               std::vector<GameUi::UiQuad>& out) const;

private:
    /// @brief A pass's time since the numbers last changed. Plain data.
    struct PassSum
    {
        std::string name;   ///< Its name.
        float total = 0.0F; ///< Milliseconds, of every frame together.
    };

    /// @brief Works out the numbers from what was summed up, and starts summing again.
    void refresh();

    OverlayMode m_mode = OverlayMode::Off;
    std::array<float, c_keptFrames> m_times{}; ///< A ring of frame times, milliseconds.
    std::size_t m_next = 0;                    ///< Where the next one goes.
    std::size_t m_count = 0;                   ///< How many there are.
    std::uint32_t m_frames = 0;                ///< Frames since the numbers changed, and their sums:
    std::uint32_t m_timedFrames = 0;           ///< those the GPU was timed in;
    float m_frameSum = 0.0F;                   ///< frame times;
    float m_cpuSum = 0.0F;                     ///< work;
    float m_gpuSum = 0.0F;                     ///< the GPU's work;
    std::vector<PassSum> m_passes{};           ///< the GPU's passes.
    OverlayFigures m_figures;
    OverlayScene m_scene{};
    std::string m_gpu;     ///< The GPU's name; empty without update().
    std::string m_backend; ///< The graphics API's name.
    Rhi::GpuMemoryStats m_memory{};
    std::size_t m_cpuMemory = 0; ///< Bytes the engine has allocated; 0 when that isn't tracked (Release).
};
} // namespace Meow2::Renderer
