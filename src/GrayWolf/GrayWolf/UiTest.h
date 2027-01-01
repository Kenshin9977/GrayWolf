#pragma once

// ui-test: the GUI's own tests, on Dear ImGui Test Engine. The shell runs hidden with settings, temporary
// files and folders of its own (the user's graywolf.json is neither read nor written), offline, with nothing
// opened in Windows; the tests click and type in it as a user does, and every window they open has its
// layout checked. Dev builds only, and only when x64\imgui-test holds the engine
// (tools\fetch-imgui-test.ps1): GW_UI_TESTS. The engine has a licence of its own: never in a Release.
//
//   ImGuiShell.Tests.cpp         the runner: the engine, the sizes, the captures, the report
//   ImGuiShell.Tests.Layout.cpp  the layout checks (clipped, overlapping, outside, a dialog's buttons...)
//   ImGuiShell.Tests.Flows.cpp   the flows and the screens: a new window or dialog is added there
// The checks/ tests are the checks' own proof: each on a window broken on purpose, then on the same one put right.

struct IDXGISwapChain;
struct CliOptions;
class LoadGamePanel;
namespace ShellUi { struct ShellState; }

// What the shell calls when something else than the user drives it (RunImGuiShell); none does in a Release.
class ShellDriver
{
public:
    virtual ~ShellDriver() = default;
    // The window's client size wanted, W and H as they are now: true when it is another one
    virtual bool Size(int& W, int& H) = 0;
    // The fonts' and style's scale wanted: true when they are to be loaded again
    virtual bool FontScale(float& Scale) = 0;
    // ImGui and the panels are there, no frame drawn yet
    virtual void Start(ShellUi::ShellState& S, LoadGamePanel& Panel) = 0;
    // Settings > Folders' and the update banner's "Restart now", in place of the restart
    virtual void RestartAsked() = 0;
    // File > Exit or the window's cross, once nothing is left to ask, in place of the end
    virtual void CloseAsked() = 0;
    virtual void BeforeRender() = 0;
    // The frame is in the back buffer; true: the last one
    virtual bool Drawn(IDXGISwapChain* Swap) = 0;
    virtual void Presented() = 0;
    // Around ImGui::DestroyContext
    virtual void Stop() = 0;
    virtual void Destroyed() = 0;
};

#ifdef GW_UI_TESTS
namespace UiTests
{
    bool IsRun(int argc, char** argv);
    // Before the settings are loaded
    void Isolate();
    int Run(const CliOptions& Options);
}
#endif
