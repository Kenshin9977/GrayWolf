#pragma once

// What ui-test's files share (UiTest.h)
#ifdef GW_UI_TESTS

#include "imgui.h"
#include "imgui_te_engine.h"
#include "imgui_te_context.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class LoadGamePanel;
namespace ShellUi { struct ShellState; }

namespace UiTests
{
    // One thing a check found on a screen. Rect: what to frame in the capture.
    struct Finding
    {
        std::string Check, Window, What;
        ImVec2 Min, Max;
    };

    struct Screen
    {
        int Width = 1920, Height = 1080;
        float Scale = 1.0f;
        std::string Name() const;   // "1920x1080", "1920x1080 font x1.5"
    };

    // The run, for the tests: on the tests' thread, the shell's stopped meanwhile (the engine's coroutine)
    class Session
    {
    public:
        virtual ~Session() = default;
        virtual ShellUi::ShellState& Shell() = 0;
        virtual LoadGamePanel& Panel() = 0;
        virtual std::filesystem::path Folder() const = 0;   // the run's own, for what a flow writes
        // The install the flows read, its disk reader in Game; empty: none on this machine
        virtual std::string Install(std::string& Game) = 0;
        virtual int Restarts() const = 0;                   // "Restart now" pressed so far
        virtual int Closes() const = 0;                     // the times GrayWolf would have closed
        // What was opened in Windows (paths, links) since the last call
        virtual std::vector<std::string> TakeOpened() = 0;
        // The path the next file dialogs answer ("": cancelled)
        virtual void AnswerDialogs(const std::string& Path) = 0;
        // The window and the fonts at that size, drawn until settled
        virtual void Show(ImGuiTestContext* Ctx, const Screen& S) = 0;
        // Every window drawn now checked: the findings not already known are the test's errors, with a
        // capture of the screen. Name: the screen's, for the capture and the report.
        virtual void Check(ImGuiTestContext* Ctx, const std::string& Name) = 0;
        // The text the whole window shows now, scrolled away too (ImGui's log)
        virtual std::string Text(ImGuiTestContext* Ctx) = 0;
        virtual void Skip(ImGuiTestContext* Ctx, const std::string& Why) = 0;
    };

    // Waits, drawing, until Done or Seconds of real time are over
    bool WaitFor(ImGuiTestContext* Ctx, double Seconds, const std::function<bool()>& Done);

    std::vector<Finding> CheckLayout(ImGuiTestContext* Ctx);   // ImGuiShell.Tests.Layout.cpp
    // A finding of today's GUI left for the user to settle: reported, not a failure. Why, or nullptr.
    const char* Known(const Finding& F);

    void AddTests(ImGuiTestEngine* Engine, Session& S);         // ImGuiShell.Tests.Flows.cpp
    void AddChecks(ImGuiTestEngine* Engine);                    // ImGuiShell.Tests.Layout.cpp
}

#endif
