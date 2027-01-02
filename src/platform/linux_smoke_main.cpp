#if !defined(_WIN32)

#include "code/code_view.h"
#include "code/syntax.h"
#include "code/text_buffer.h"
#include "platform/host.h"
#include "platform/process.h"
#include "settings/settings.h"
#include "ui/theme.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <imgui.h>
#include <string>
#include <string_view>

namespace next {
std::string PanelTitle(std::string_view id) { return std::string(id); }
} // namespace next

namespace {

constexpr const char* kSampleCode = R"(// NextEditor running natively on Linux (SDL3 + OpenGL3)
#include <iostream>
#include <string>
#include <vector>

struct Point {
    double x = 0.0;
    double y = 0.0;
};

int main() {
    std::vector<std::string> platforms = {"Windows", "Linux", "macOS"};
    for (const auto& name : platforms) {
        std::cout << "NextEditor -> " << name << '\n';
    }
    return 0;
}
)";

} // namespace

int main(int argc, char** argv) {
    next::Host::Options options;
    options.width = 1120;
    options.height = 720;
    int maxFrames = 0;
    std::string capturePath;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--hidden") == 0) {
            options.hidden = true;
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            maxFrames = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--capture") == 0 && i + 1 < argc) {
            capturePath = argv[++i];
        }
    }

    next::Host host;
    if (!host.Open(options, {})) {
        std::fprintf(stderr, "Failed to open SDL3 + OpenGL3 host\n");
        return 1;
    }
    host.SetTitle("NextEditor — Linux (SDL3 + OpenGL3)");

    namespace fs = std::filesystem;
    const fs::path exeDir = next::OwnProgram().parent_path();
    fs::path defaults;
    for (const fs::path& candidate : {
             fs::path("settings/editor-default.json"),
             exeDir / "settings/editor-default.json",
             exeDir / "../../settings/editor-default.json",
         }) {
        if (fs::exists(candidate)) {
            defaults = candidate;
            break;
        }
    }
    if (defaults.empty()) {
        std::fprintf(stderr, "Could not find settings/editor-default.json\n");
        return 1;
    }
    if (const std::string problem = next::GetSettings().Declare(defaults); !problem.empty()) {
        std::fprintf(stderr, "Failed to load %s: %s\n", defaults.c_str(), problem.c_str());
        return 1;
    }
    next::LoadFonts("", "");
    next::ApplyTheme(host.Scale());

    next::TextBuffer buffer(kSampleCode);
    const next::Language& cpp = next::LanguageOf("main.cpp");
    next::CodeView view(buffer, cpp);

    int frame = 0;
    host.Run([&]() {
        ++frame;
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                           ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                           ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
        if (ImGui::Begin("##nexteditor-linux-root", nullptr, flags)) {
            ImGui::Dummy(ImVec2(0, 6));
            ImGui::Indent(12.0f);
            ImGui::Text("NextEditor (Linux)  |  SDL3 + OpenGL3  |  %s  |  Scale %.2f", host.GraphicsCard().c_str(), host.Scale());
            ImGui::Unindent(12.0f);
            ImGui::Separator();
            view.Draw({}, nullptr);
        }
        ImGui::End();
        ImGui::PopStyleVar(3);

        if (!capturePath.empty() && frame == (maxFrames > 1 ? maxFrames - 1 : 1)) {
            host.CaptureTo(capturePath);
        }
        if (maxFrames > 0 && frame >= maxFrames) {
            host.CloseNow();
        }
    });

    std::printf("OK frames=%d gpu=%s scale=%.2f\n", frame, host.GraphicsCard().c_str(), host.Scale());
    return 0;
}

#endif
