/// @file
/// @brief Meow2Renderer's ImGui windows.

#include "RendererUi.h"

#include "SceneView.h"

#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Memory/TrackingAllocator.h>
#include <Meow2/Math/Scalar.h>

#include <imgui.h>
#include <imgui_internal.h> // DockBuilder: the default layout

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>
#include <numeric>
#include <set>
#include <utility>

namespace Meow2::RendererApp
{
namespace
{
/// @brief The scenes suggested for M6 (milestones.md), in their groups.
struct Suggested
{
    std::string_view group; ///< What they test.
    std::string_view name;  ///< The model's folder name.
};

constexpr std::array<Suggested, 25> c_suggested{{
    {"First light", "Box"},
    {"First light", "BoxTextured"},
    {"First light", "Duck"},
    {"First light", "Avocado"},
    {"Coordinates", "OrientationTest"},
    {"Coordinates", "NegativeScaleTest"},
    {"Coordinates", "TextureCoordinateTest"},
    {"PBR", "MetalRoughSpheres"},
    {"PBR", "MetalRoughSpheresNoTextures"},
    {"PBR", "EnvironmentTest"},
    {"Normal maps", "NormalTangentTest"},
    {"Normal maps", "NormalTangentMirrorTest"},
    {"Textures and colour", "TextureSettingsTest"},
    {"Textures and colour", "TextureTransformTest"},
    {"Textures and colour", "VertexColorTest"},
    {"Transparency", "AlphaBlendModeTest"},
    {"Showcase", "DamagedHelmet"},
    {"Showcase", "FlightHelmet"},
    {"Showcase", "WaterBottle"},
    {"Showcase", "BoomBox"},
    {"Showcase", "Lantern"},
    {"Showcase", "Corset"},
    {"Showcase", "SciFiHelmet"},
    {"Stress", "Sponza"},
    {"Stress", "ABeautifulGame"},
}};

/// @brief Bytes as text with a unit.
std::string formatBytes(std::uint64_t bytes)
{
    constexpr std::array<std::string_view, 4> c_units{"B", "KiB", "MiB", "GiB"};
    auto value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < c_units.size())
    {
        value /= 1024.0;
        ++unit;
    }
    return unit == 0 ? std::format("{} B", bytes) : std::format("{:.1f} {}", value, c_units[unit]);
}

/// @brief The command line that fetches one sample: cmake running the fetch script.
std::string fetchCommand(const std::string& name)
{
#ifdef _WIN32
    // cmd.exe strips the outer quotes of a command that starts with one, so the whole line is quoted once more.
    return std::format(R"(""{}" -P "{}" {}")", MEOW2_CMAKE_COMMAND, MEOW2_FETCH_SCRIPT, name);
#else
    return std::format(R"("{}" -P "{}" {})", MEOW2_CMAKE_COMMAND, MEOW2_FETCH_SCRIPT, name);
#endif
}
} // namespace

namespace
{
/// @brief Whether a character may appear in a model folder name.
bool isModelNameCharacter(char c)
{
    const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    const bool digit = c >= '0' && c <= '9';
    return letter || digit || c == '-' || c == '_';
}
} // namespace

bool isModelName(std::string_view name)
{
    return !name.empty() && name.size() < 128 && std::ranges::all_of(name, isModelNameCharacter);
}

std::vector<SampleEntry> listSamples(const std::filesystem::path& sampleRoot)
{
    std::vector<SampleEntry> samples;
    std::set<std::string> listed;
    for (const Suggested& suggested : c_suggested)
    {
        const std::string name{suggested.name};
        samples.push_back({.name = name,
                           .group = std::string{suggested.group},
                           .downloaded = !findSample(sampleRoot, name).empty(),
                           .hasGltf = !findSampleFile(sampleRoot, name, false).empty(),
                           .hasGlb = !findSampleFile(sampleRoot, name, true).empty()});
        listed.insert(name);
    }
    // Every other model the sparse checkout has downloaded.
    std::vector<std::string> others;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(sampleRoot / "Models", error))
    {
        const std::string name = entry.path().filename().string();
        if (entry.is_directory(error) && !listed.contains(name) && !findSample(sampleRoot, name).empty())
        {
            others.push_back(name);
        }
    }
    std::ranges::sort(others);
    for (std::string& name : others)
    {
        const bool gltf = !findSampleFile(sampleRoot, name, false).empty();
        const bool glb = !findSampleFile(sampleRoot, name, true).empty();
        samples.push_back(
            {.name = std::move(name), .group = "Downloaded", .downloaded = true, .hasGltf = gltf, .hasGlb = glb});
    }
    return samples;
}

Math::Vec3 sunDirection(const SunControls& sun)
{
    const float elevation = Math::toRadians(sun.elevationDegrees);
    const float azimuth = Math::toRadians(sun.azimuthDegrees);
    return {std::cos(elevation) * std::sin(azimuth), std::sin(elevation), std::cos(elevation) * std::cos(azimuth)};
}

Scene::Environment environmentFrom(const SunControls& sun)
{
    Scene::Environment environment = sun.environment; // what has no control keeps its value
    environment.sunElevation = sun.elevationDegrees;
    environment.sunAzimuth = sun.azimuthDegrees;
    environment.sunIntensity = sun.intensity;
    environment.exposure = sun.exposure;
    environment.mode = sun.mode;
    environment.background = sun.background;
    return environment;
}

void applyEnvironment(const Scene::Environment& environment, SunControls& sun)
{
    sun.environment = environment;
    sun.elevationDegrees = environment.sunElevation;
    sun.azimuthDegrees = environment.sunAzimuth;
    sun.intensity = environment.sunIntensity;
    sun.exposure = environment.exposure;
    sun.mode = environment.mode;
    sun.background = environment.background;
}

StatsActions drawStatsWindow(const StatsInfo& info, const UiFonts& fonts, SunControls* sun)
{
    StatsActions actions;
    // Sizes in unscaled units times the display scale (style.FontScaleDpi), like everything else in the UI.
    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowPos(ImVec2{10.0F * scale, 10.0F * scale}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2{340.0F * scale, 0.0F}, ImGuiCond_FirstUseEver);
    // "###Stats" keeps the window's ID (and its position) whatever the title says.
    if (!ImGui::Begin("STATS###Stats"))
    {
        ImGui::End();
        return actions;
    }
    drawWindowAccents();
    pushMonoFont(fonts); // figures line up in a monospace font
    const float average = info.frames != nullptr ? info.frames->average() : 0.0F;
    ImGui::Text("%.2f ms  (%.0f FPS)", static_cast<double>(average),
                average > 0.0F ? 1000.0 / static_cast<double>(average) : 0.0);
    if (info.frames != nullptr)
    {
        const std::array<float, Time::FrameTimes::c_capacity> times = info.frames->ordered();
        const float top = std::max(info.frames->worst(), 1.0F);
        ImGui::PlotLines("##frames", times.data(), static_cast<int>(times.size()), 0, nullptr, 0.0F, top * 1.1F,
                         ImVec2{-1.0F, 50.0F * scale});
        ImGui::Text("Worst %.2f ms (last %zu frames)", static_cast<double>(info.frames->worst()), times.size());
    }
    popMonoFont();

    ImGui::SeparatorText("GPU");
    pushMonoFont(fonts);
    ImGui::Text("%.*s on %.*s", static_cast<int>(info.backend.size()), info.backend.data(),
                static_cast<int>(info.gpu.size()), info.gpu.data());
    ImGui::Text("%u x %u pixels", info.width, info.height);
    ImGui::Text("Memory: %s of %s budget", formatBytes(info.gpuMemory.usedBytes).c_str(),
                formatBytes(info.gpuMemory.budgetBytes).c_str());
    if (info.validationErrors > 0)
    {
        ImGui::TextColored(UiColors::c_accentBright, "Validation errors: %llu",
                           static_cast<unsigned long long>(info.validationErrors));
    }
    popMonoFont();
    if (ImGui::Button("SWITCH BACKEND (F10)"))
    {
        actions.switchBackend = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("CAPTURE (F11)"))
    {
        actions.capture = true;
    }

    ImGui::SeparatorText("SCENE");
    pushMonoFont(fonts);
    ImGui::Text("%.*s", static_cast<int>(info.scene.size()), info.scene.data());
    ImGui::Text("Entities %zu, instances %u", info.entities, info.instances);
    ImGui::Text("Meshes %u, materials %u, textures %u", info.meshes, info.materials, info.textures);
    if (!info.drawPath.empty())
    {
        ImGui::Text("Drawn: %.*s", static_cast<int>(info.drawPath.size()), info.drawPath.data());
    }
    if (info.meshlets.valid)
    {
        // Out of every opaque instance's meshlets: what's left after culling instances, then meshlets.
        ImGui::Text("Meshlets %u of %u", info.meshlets.meshletsDrawn, info.meshlets.meshlets);
        ImGui::Text("Triangles %u of %llu", info.meshlets.trianglesDrawn,
                    static_cast<unsigned long long>(info.meshlets.triangles));
    }
    if (info.occlusion.valid)
    {
        ImGui::Text("In view %u, hidden %u (and %u meshlets)", info.occlusion.instances, info.occlusion.instancesHidden,
                    info.occlusion.meshletsHidden);
        ImGui::Text("Drawn simpler %u", info.occlusion.instancesSimpler);
    }
    if (info.shadowCascades > 0)
    {
        // Static casters are drawn only when a cascade moves, the sun turns or the scene changes: this should rarely
        // rise.
        ImGui::Text("Shadows: %u cascades, static redrawn %u times", info.shadowCascades, info.staticShadowRedraws);
    }
    if (info.importMilliseconds > 0.0)
    {
        ImGui::Text("Opened in %.0f ms", info.importMilliseconds);
    }
    popMonoFont();

    if (sun != nullptr)
    {
        ImGui::SeparatorText("SUN");
        ImGui::SliderFloat("ELEVATION", &sun->elevationDegrees, -10.0F, 90.0F, "%.0f deg");
        ImGui::SliderFloat("DIRECTION", &sun->azimuthDegrees, -180.0F, 180.0F, "%.0f deg");
        ImGui::SliderFloat("SIZE", &sun->environment.sunSize, 0.0F, 10.0F, "%.2f deg"); // softer shadows
        ImGui::Checkbox("RAY-TRACED SHADOWS", &sun->environment.rayTracedShadows);
        ImGui::Checkbox("AMBIENT OCCLUSION", &sun->environment.ambientOcclusion);
        ImGui::Checkbox("SCREEN REFLECTIONS", &sun->environment.screenReflections);
        ImGui::Checkbox("FOG", &sun->environment.fog);
        if (sun->environment.fog)
        {
            ImGui::SliderFloat("FOG DENSITY", &sun->environment.fogDensity, 0.0F, 1.0F, "%.3f",
                               ImGuiSliderFlags_Logarithmic);
            ImGui::Checkbox("LIGHT SHAFTS", &sun->environment.lightShafts);
        }
        ImGui::SliderFloat("INTENSITY", &sun->intensity, 0.1F, 20.0F, "%.1f", ImGuiSliderFlags_Logarithmic);
        ImGui::SliderFloat("EXPOSURE", &sun->exposure, 0.1F, 8.0F, "%.2f", ImGuiSliderFlags_Logarithmic);
        ImGui::Checkbox("AUTO EXPOSURE", &sun->environment.autoExposure);
        ImGui::Checkbox("BLOOM", &sun->environment.bloom);
        if (sun->environment.bloom)
        {
            ImGui::SliderFloat("GLOW", &sun->environment.bloomIntensity, 0.0F, 3.0F, "%.2f");
            ImGui::SliderFloat("THRESHOLD", &sun->environment.bloomThreshold, 0.0F, 4.0F, "%.2f");
            ImGui::SliderFloat("SPREAD", &sun->environment.bloomSpread, 0.0F, 1.0F, "%.2f");
        }
        if (ImGui::TreeNode("LOOK"))
        {
            Meow2::Scene::Environment& look = sun->environment;
            ImGui::SliderFloat("CONTRAST", &look.contrast, 0.0F, 3.0F, "%.2f");
            ImGui::SliderFloat("SATURATION", &look.saturation, 0.0F, 3.0F, "%.2f");
            ImGui::SliderFloat("TEMPERATURE", &look.temperature, -1.0F, 1.0F, "%.2f");
            ImGui::SliderFloat("TINT", &look.tint, -1.0F, 1.0F, "%.2f");
            ImGui::ColorEdit3("SHADOWS", &look.shadowTint.r, ImGuiColorEditFlags_Float);
            ImGui::ColorEdit3("MIDTONES", &look.midtoneTint.r, ImGuiColorEditFlags_Float);
            ImGui::ColorEdit3("HIGHLIGHTS", &look.highlightTint.r, ImGuiColorEditFlags_Float);
            ImGui::SliderFloat("VIGNETTE", &look.vignette, 0.0F, 1.0F, "%.2f");
            ImGui::SliderFloat("FILM GRAIN", &look.filmGrain, 0.0F, 1.0F, "%.2f");
            ImGui::SliderFloat("FRINGING", &look.colorFringing, 0.0F, 1.0F, "%.2f");
            ImGui::Checkbox("DEPTH OF FIELD", &look.depthOfField);
            if (look.depthOfField)
            {
                ImGui::SliderFloat("FOCUS", &look.focusDistance, 0.05F, 200.0F, "%.2f m", ImGuiSliderFlags_Logarithmic);
                ImGui::SliderFloat("SHARP ZONE", &look.focusRange, 0.0F, 50.0F, "%.2f m", ImGuiSliderFlags_Logarithmic);
                ImGui::SliderFloat("BLUR", &look.focusBlur, 0.0F, 5.0F, "%.2f %%");
            }
            ImGui::Checkbox("MOTION BLUR", &look.motionBlur);
            if (look.motionBlur)
            {
                ImGui::SliderFloat("SHUTTER", &look.motionBlurAmount, 0.0F, 2.0F, "%.2f");
            }
            ImGui::TreePop();
        }
        ImGui::Checkbox("BOUNCED LIGHT", &sun->environment.bouncedLight);
        if (sun->environment.bouncedLight)
        {
            ImGui::SliderFloat("BOUNCE", &sun->environment.bounceIntensity, 0.0F, 4.0F, "%.2f");
            int quality = static_cast<int>(sun->environment.bounceQuality);
            if (ImGui::Combo("QUALITY", &quality, "Low\0Medium\0High\0"))
            {
                sun->environment.bounceQuality = static_cast<Meow2::Scene::BounceQuality>(quality);
            }
            int tracing = static_cast<int>(sun->environment.bounceTracing);
            if (ImGui::Combo("TRACING", &tracing, "Auto\0Voxels\0"))
            {
                sun->environment.bounceTracing = static_cast<Meow2::Scene::BounceTracing>(tracing);
            }
        }
    }

    // Section headers stay grey: ImGui gives them the colour of selected rows, which the theme makes red.
    ImGui::PushStyleColor(ImGuiCol_Header, UiColors::c_frame);
    const bool memoryOpen = ImGui::CollapsingHeader("MEMORY###Memory");
    ImGui::PopStyleColor();
    if (memoryOpen)
    {
        if (ImGui::BeginTable("memory", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("TAG");
            ImGui::TableSetupColumn("CPU");
            ImGui::TableSetupColumn("GPU");
            ImGui::TableHeadersRow();
            pushMonoFont(fonts);
            for (std::size_t i = 0; i < Memory::c_memTagCount; ++i)
            {
                const auto tag = static_cast<Memory::MemTag>(i);
                const std::size_t cpu = Memory::globalTracker().stats(tag).currentBytes;
                const std::uint64_t gpu = info.gpuMemory.bytesByTag[i];
                if (cpu == 0 && gpu == 0)
                {
                    continue;
                }
                const std::string_view name = Memory::memTagName(tag);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%.*s", static_cast<int>(name.size()), name.data());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(formatBytes(cpu).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(formatBytes(gpu).c_str());
            }
            popMonoFont();
            ImGui::EndTable();
        }
        if constexpr (!Memory::c_memoryTrackingAvailable)
        {
            ImGui::TextDisabled("CPU memory isn't tracked in Release builds.");
        }
    }
    ImGui::End();
    return actions;
}

ScenesWindow::ScenesWindow(std::filesystem::path sampleRoot, Jobs::JobSystem& jobs, Log::Logger& log)
    : m_sampleRoot(std::move(sampleRoot))
    , m_jobs(jobs)
    , m_log(log)
    , m_samples(listSamples(m_sampleRoot))
{
}

ScenesWindow::~ScenesWindow() = default; // m_fetchJob's destructor waits for a running fetch

void ScenesWindow::startFetch(const std::string& name)
{
    if (!isModelName(name) || !m_fetching.empty())
    {
        return;
    }
    m_fetching = name;
    m_fetchResult = std::make_shared<std::atomic<int>>(-1);
    // The script prints its progress to the console; the job only waits for it. A command from fixed paths and a
    // checked model name, so nothing in it comes from outside.
    m_fetchJob = m_jobs.run([command = fetchCommand(name), result = m_fetchResult]
                            { result->store(std::system(command.c_str())); });
    MEOW2_LOG_INFO(m_log, "Fetching the {} sample…", name);
}

void dockWindows()
{
    // Window titles with their ### IDs, as each window passes them to ImGui::Begin().
    constexpr std::array<const char*, 7> c_panelWindows{"STATS###Stats",
                                                        "SCENES###Scenes",
                                                        "DEBUG###Debug",
                                                        "RENDER GRAPH###RenderGraph",
                                                        "FRAME CAPTURE###FrameCapture",
                                                        "SETTINGS###Settings",
                                                        "CAMERA###Camera"};
    const ImGuiID dockSpace = ImGui::GetID("Meow2RendererDockSpace");
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (ImGui::DockBuilderGetNode(dockSpace) == nullptr)
    {
        // DockBuilder is ImGui's internal API (imgui_internal.h), the documented way to make a layout in code.
        ImGui::DockBuilderAddNode(dockSpace, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockSpace, viewport->WorkSize);
        ImGuiID centre = dockSpace;
        const ImGuiID panel = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, 0.24F, nullptr, &centre);
        const ImGuiID bottom = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.25F, nullptr, &centre);
        for (const char* window : c_panelWindows)
        {
            ImGui::DockBuilderDockWindow(window, panel);
        }
        ImGui::DockBuilderDockWindow("CONSOLE###Console", bottom);
        ImGui::DockBuilderFinish(dockSpace);
    }
    ImGui::DockSpaceOverViewport(dockSpace, viewport, ImGuiDockNodeFlags_PassthruCentralNode);
}

std::optional<SceneRequest> ScenesWindow::draw(std::string_view current, std::string_view error,
                                               std::string_view status, const UiFonts& fonts)
{
    std::optional<SceneRequest> request;

    // A finished fetch: refresh the list, so the model's .gltf and .glb buttons appear. Nothing opens by itself.
    if (!m_fetching.empty() && m_fetchJob.done())
    {
        const int code = m_fetchResult->load();
        if (code == 0)
        {
            MEOW2_LOG_INFO(m_log, "Fetched {}", m_fetching);
            m_samples = listSamples(m_sampleRoot);
        }
        else
        {
            MEOW2_LOG_ERROR(m_log, "Fetching {} failed (exit code {}); see the console", m_fetching, code);
        }
        m_fetching.clear();
    }

    // Top right, so it never covers the stats window on the left.
    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowPos(
        ImVec2{std::max(ImGui::GetIO().DisplaySize.x - 350.0F * scale, 360.0F * scale), 10.0F * scale},
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2{340.0F * scale, 420.0F * scale}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("SCENES###Scenes"))
    {
        ImGui::End();
        return request;
    }
    drawWindowAccents();
    ImGui::TextDisabled("OPEN");
    ImGui::SameLine();
    pushMonoFont(fonts);
    ImGui::TextWrapped("%.*s", static_cast<int>(current.size()), current.data());
    popMonoFont();
    if (!error.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, UiColors::c_accentBright);
        ImGui::TextWrapped("%.*s", static_cast<int>(error.size()), error.data());
        ImGui::PopStyleColor();
    }
    if (!status.empty())
    {
        pushMonoFont(fonts);
        ImGui::TextWrapped("%.*s", static_cast<int>(status.size()), status.data());
        popMonoFont();
    }
    // The open model or scene file as .m2scene: next to the model, or over the scene file (the sun is saved too).
    ImGui::BeginDisabled(current.empty());
    if (ImGui::Button("SAVE AS .M2SCENE"))
    {
        request = SceneRequest{.file = {}, .save = true};
    }
    ImGui::EndDisabled();

    // The sample list, by group. A grey name isn't downloaded yet (FETCH below). A downloaded one has a button per
    // version beside it: .GLTF (JSON with separate buffers and images) or .GLB (one binary file).
    if (ImGui::BeginListBox("##samples", ImVec2{-1.0F, ImGui::GetTextLineHeightWithSpacing() * 14.0F}))
    {
        std::string_view group;
        for (std::size_t i = 0; i < m_samples.size(); ++i)
        {
            const SampleEntry& sample = m_samples[i];
            if (sample.group != group)
            {
                group = sample.group;
                std::string heading = sample.group;
                std::transform(heading.begin(), heading.end(), heading.begin(),
                               [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
                ImGui::SeparatorText(heading.c_str());
            }
            if (!sample.downloaded)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            }
            const bool open = sample.name + ".gltf" == current || sample.name + ".glb" == current;
            std::string label = sample.name;
            if (open)
            {
                label += "  (open)";
            }
            // Room for the two buttons on the right of a downloaded sample's row.
            const float buttons = sample.downloaded ? 110.0F * scale : 0.0F;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(label.c_str(), m_selected == i, ImGuiSelectableFlags_AllowDoubleClick,
                                  ImVec2{std::max(ImGui::GetContentRegionAvail().x - buttons, 1.0F), 0.0F}))
            {
                m_selected = i;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && sample.downloaded)
                {
                    request = SceneRequest{.file = findSample(m_sampleRoot, sample.name), .save = false};
                }
            }
            if (!sample.downloaded)
            {
                ImGui::PopStyleColor();
            }
            else
            {
                const auto versionButton = [&](const char* text, bool present, bool binary)
                {
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!present);
                    if (ImGui::SmallButton(text))
                    {
                        m_selected = i;
                        request =
                            SceneRequest{.file = findSampleFile(m_sampleRoot, sample.name, binary), .save = false};
                    }
                    ImGui::EndDisabled();
                };
                versionButton(".GLTF", sample.hasGltf, false);
                versionButton(".GLB", sample.hasGlb, true);
            }
            ImGui::PopID();
        }
        ImGui::EndListBox();
    }

    if (m_selected < m_samples.size())
    {
        const SampleEntry& selected = m_samples[m_selected];
        if (!selected.downloaded)
        {
            ImGui::BeginDisabled(!m_fetching.empty());
            if (ImGui::Button("FETCH"))
            {
                startFetch(selected.name);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        if (ImGui::Button("CUBE GRID"))
        {
            request = SceneRequest{};
        }
    }
    if (!m_fetching.empty())
    {
        ImGui::Text("Fetching %s…", m_fetching.c_str());
    }

    ImGui::SeparatorText("ANY FILE");
    ImGui::SetNextItemWidth(-60.0F * scale);
    const bool entered = ImGui::InputTextWithHint("##path", ".gltf or .glb path", m_path.data(), m_path.size(),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("OPEN##path") || entered) && m_path[0] != '\0')
    {
        // UTF-8 from ImGui: as a char8_t string, so non-ASCII paths work on Windows too.
        request =
            SceneRequest{.file = std::filesystem::path{reinterpret_cast<const char8_t*>(m_path.data())}, .save = false};
    }
    pushMonoFont(fonts);
    ImGui::TextDisabled("%s", m_sampleRoot.string().c_str());
    popMonoFont();
    ImGui::End();
    return request;
}
} // namespace Meow2::RendererApp
