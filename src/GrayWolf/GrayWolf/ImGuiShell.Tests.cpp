#include "stdafx.h"

// ui-test's runner (UiTest.h): the engine driven by the shell's frames, the window's sizes, the captures, the report.
#include "UiTest.h"

#ifdef GW_UI_TESTS

#include "UiTest.Internal.h"

#include "AppLog.h"
#include "CliOptions.h"
#include "CliSupport.h"
#include "DiskGame.h"
#include "GameInstalls.h"
#include "ImGuiLoadGamePanel.h"
#include "ImGuiShell.h"
#include "ImGuiShell.Internal.h"
#include "ModelPreview.h"   // SavePreviewPng
#include "SettingsManager.h"
#include "UiAsync.h"
#include "WraithX.h"

#include "DirectXTex.h"     // CaptureTexture
#include "imgui_internal.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace
{
    fs::path RunFolder;      // settings, temporary files, exports: removed at the end

    double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    std::string FileName(std::string S)
    {
        for (char& C : S)
            if (!isalnum((unsigned char)C) && C != '.' && C != '-') C = '_';
        return S;
    }

    class Runner final : public ShellDriver, public UiTests::Session
    {
    public:
        Runner(const CliOptions& Options, UiTests::Screen Flows) : O(Options), Wanted(Flows), FlowScreen(Flows)
        {
            Out = fs::absolute(O.Out.empty() ? "ui-test" : O.Out);
            std::error_code Ec;
            fs::create_directories(Out, Ec);
        }

        // --- the shell's side
        bool Size(int& W, int& H) override
        {
            if (W == Wanted.Width && H == Wanted.Height) return false;
            W = Wanted.Width;
            H = Wanted.Height;
            return true;
        }
        bool FontScale(float& Scale) override
        {
            if (Loaded == Wanted.Scale) return false;
            Scale = Loaded = Wanted.Scale;
            return true;
        }
        void Start(ShellUi::ShellState& State, LoadGamePanel& LoadGame) override
        {
            S = &State;
            P = &LoadGame;
            Engine = ImGuiTestEngine_CreateContext();
            ImGuiTestEngineIO& Io = ImGuiTestEngine_GetIO(Engine);
            Io.ConfigSavedSettings = false;
            Io.ConfigRunSpeed = ImGuiTestRunSpeed_Fast;
            Io.ConfigMouseDrawCursor = false;
            Io.ConfigVerboseLevel = ImGuiTestVerboseLevel_Info;
            Io.ConfigVerboseLevelOnError = ImGuiTestVerboseLevel_Debug;
            Io.ConfigWatchdogWarning = 60.0f;
            Io.ConfigWatchdogKillTest = 600.0f;
            Io.ConfigCaptureEnabled = false;   // the frames are captured here, off the swap chain
            UiTests::AddChecks(Engine);
            UiTests::AddTests(Engine, *this);
            ImGuiTestEngine_Start(Engine, ImGui::GetCurrentContext());
            ImVector<ImGuiTest*> Tests;
            ImGuiTestEngine_GetTestList(Engine, &Tests);
            // each test says it starts, first: what a crash leaves in the report
            static std::map<const ImGuiTest*, decltype(ImGuiTest::TestFunc)> Bodies;
            static Runner* Of;
            Of = this;
            for (ImGuiTest* T : Tests)
            {
                Bodies[T] = T->TestFunc;
                T->TestFunc = [](ImGuiTestContext* Ctx) {
                    Of->Unfinished(std::format("{}/{}", Ctx->Test->Category, Ctx->Test->Name));
                    Bodies[Ctx->Test](Ctx);
                };
            }
            for (ImGuiTest* T : Tests)
                if ((std::string(T->Category) + "/" + T->Name).find(O.UiTestFilter) != std::string::npos) ImGuiTestEngine_QueueTest(Engine, T);
            Began = Now();
        }
        void RestartAsked() override { RestartCount++; }
        void CloseAsked() override { CloseCount++; }
        void BeforeRender() override
        {
            if (std::exchange(WantText, false))
            {
                SeenText = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            }
            // (a test may run between this and Drawn: the capture is of a frame its marks are in)
            CaptureNow = std::exchange(CaptureName, {});
            ImDrawList* Draw = ImGui::GetForegroundDrawList();
            for (const auto& F : Marks)
                Draw->AddRect(ImVec2(F.Min.x - 2, F.Min.y - 2), ImVec2(F.Max.x + 2, F.Max.y + 2), IM_COL32(255, 40, 40, 255), 0.0f, 2.0f);
        }
        bool Drawn(IDXGISwapChain* Swap) override
        {
            // a test that failed since: the screen as it stood, the frame before (its popups are closed at its end)
            if (Engine)
            {
                ImVector<ImGuiTest*> Tests;
                ImGuiTestEngine_GetTestList(Engine, &Tests);
                for (ImGuiTest* T : Tests)
                    if (T->Output.Status == ImGuiTestStatus_Error && std::find(Captured.begin(), Captured.end(), T) == Captured.end())
                    {
                        Captured.push_back(T);
                        if (Last) Save(Last.Get(), std::format("FAILED {}-{}", T->Category, T->Name));
                    }
            }
            ComPtr<ID3D11Texture2D> Back;
            if (FAILED(Swap->GetBuffer(0, __uuidof(ID3D11Texture2D), &Back))) return true;
            if (!CaptureNow.empty()) Save(Back.Get(), std::exchange(CaptureNow, {}));
            D3D11_TEXTURE2D_DESC Now2{}, Was{};
            Back->GetDesc(&Now2);
            if (Last) Last->GetDesc(&Was);
            if (Was.Width != Now2.Width || Was.Height != Now2.Height)
            {
                Now2.BindFlags = 0;
                Now2.MiscFlags = 0;
                Last.Reset();
                S->Dev->CreateTexture2D(&Now2, nullptr, &Last);
            }
            if (Last) S->Ctx->CopyResource(Last.Get(), Back.Get());
            return Engine && ImGuiTestEngine_IsTestQueueEmpty(Engine);
        }
        void Presented() override
        {
            if (Engine) ImGuiTestEngine_PostSwap(Engine);
        }
        void Stop() override
        {
            Took = Now() - Began;
            Summarize();
            Last.Reset();
            ImGuiTestEngine_Stop(Engine);
        }
        void Destroyed() override
        {
            ImGuiTestEngine_DestroyContext(Engine);
            Engine = nullptr;
        }

        // --- the tests' side
        ShellUi::ShellState& Shell() override { return *S; }
        LoadGamePanel& Panel() override { return *P; }
        fs::path Folder() const override { return RunFolder; }
        int Restarts() const override { return RestartCount; }
        int Closes() const override { return CloseCount; }
        std::string Install(std::string& Game) override
        {
            // the smallest first: an index of seconds, an export of a few files
            static const char* const Small[] = { "cod1", "cod2", "cod4", "waw", "mw2", "bo1", "mw3" };
            if (InstallPath.empty() && !Looked)
            {
                Looked = true;
                if (!O.Install.empty())
                {
                    InstallPath = O.Install;
                    if (const auto* G = DiskGame::Detect(O.Install)) InstallGame = G->Id();
                }
                else
                {
                    const auto Found = GameInstalls::Detect();
                    for (const char* Id : Small)
                        for (const auto& I : Found)
                            if (InstallPath.empty() && I.DiskId == Id) InstallPath = I.Path, InstallGame = Id;
                }
            }
            Game = InstallGame;
            return InstallPath;
        }
        std::vector<std::string> TakeOpened() override
        {
            std::lock_guard<std::mutex> Lock(OpenedLock);
            return std::exchange(Opened, {});
        }
        void AnswerDialogs(const std::string& Path) override { DialogAnswer = Path; }
        void Show(ImGuiTestContext* Ctx, const UiTests::Screen& Screen) override
        {
            Wanted = Screen;
            Ctx->Yield(8);   // resized, the fonts loaded, the docked and auto-sized windows settled
        }
        void Check(ImGuiTestContext* Ctx, const std::string& Name) override
        {
            if (Ctx->IsError()) return;
            const std::string Title = std::format("{} {}", Name, Wanted.Name());
            const std::vector<UiTests::Finding> Found = UiTests::CheckLayout(Ctx);
            Screens++;
            std::vector<UiTests::Finding> Bad;
            for (const auto& F : Found)
            {
                const char* Why = UiTests::Known(F);
                const std::string Line = std::format("{}: {}: {}", F.Check, F.Window, F.What);
                if (!Why) Bad.push_back(F);
                std::string& At = (Why ? KnownLines : BadLines)[Why ? Line + " (known: " + Why + ")" : Line];
                if (At.find(Title) == std::string::npos) At += (At.empty() ? "" : ", ") + Title;
            }
            if (!Bad.empty() || O.UiTestShots)
            {
                Marks = Bad;
                CaptureName = (Bad.empty() ? "" : "LAYOUT ") + Title;
                Ctx->Yield(3);
                Marks.clear();
                Ctx->Yield();
            }
            if (!Bad.empty()) LayoutFailures += (int)Bad.size();
        }
        std::string Text(ImGuiTestContext* Ctx) override
        {
            ImGui::LogToBuffer(0);
            ImGui::GetCurrentContext()->LogWindow = nullptr;   // every window's text, up to BeforeRender: not one window's
            WantText = true;
            Ctx->Yield();
            return SeenText;
        }
        void Skip(ImGuiTestContext* Ctx, const std::string& Why) override
        {
            Ctx->LogWarning("skipped: %s", Why.c_str());
            Skipped.push_back(std::format("{}/{}: {}", Ctx->Test->Category, Ctx->Test->Name, Why));
        }

        // The report as it is if the process ends here: a crash writes no other. The last one replaces it.
        void Unfinished(const std::string& Test)
        {
            if (O.Report.empty()) return;
            std::ofstream(O.Report) << "result=crashed\nlast_test=" << Test << "\ntests_before=" << std::max(0, Begun++ - 1)
                                    << "\nerror=the process ended during this test (a crash_dump.dmp is in the folder it was started from)\n";
        }

        void WasOpened(const std::string& Target)
        {
            std::lock_guard<std::mutex> Lock(OpenedLock);
            Opened.push_back(Target);
        }
        std::string Answer() const { return DialogAnswer; }

        bool Ok() const { return Failed == 0 && LayoutFailures == 0 && Tested > 0; }
        std::string Report() const { return Written; }

    private:
        void Save(ID3D11Texture2D* Texture, const std::string& Name)
        {
            DirectX::ScratchImage Img;
            const std::string Path = (Out / (FileName(Name) + ".png")).string();
            if (SUCCEEDED(DirectX::CaptureTexture(S->Dev.Get(), S->Ctx.Get(), Texture, Img)) && SavePreviewPng(*Img.GetImage(0, 0, 0), Path))
                Captures.push_back(Path);
            else Captures.push_back("NOT SAVED " + Path);
        }

        void Summarize()
        {
            ImVector<ImGuiTest*> Tests;
            ImGuiTestEngine_GetTestList(Engine, &Tests);
            std::string Lines;
            for (ImGuiTest* T : Tests)
            {
                if (T->Output.Status == ImGuiTestStatus_Unknown) continue;   // filtered out
                Tested++;
                const bool Good = T->Output.Status == ImGuiTestStatus_Success;
                Failed += !Good;
                Lines += std::format("test {} {}/{} {:.1f}s\n", Good ? "ok" : "FAILED", T->Category, T->Name,
                                     (double)(T->Output.EndTime - T->Output.StartTime) / 1e6);
                if (Good) continue;
                ImGuiTextBuffer Log;
                T->Output.Log.ExtractLinesForVerboseLevels(ImGuiTestVerboseLevel_Error, ImGuiTestVerboseLevel_Info, &Log);
                std::string Tail = Log.c_str();
                if (Tail.size() > 3000) Tail = "..." + Tail.substr(Tail.size() - 3000);
                Lines += Tail;
            }
            Written = std::format("tests={}\nfailed={}\nskipped={}\nscreens_checked={}\nlayout_failures={}\nlayout_known={}\nseconds={:.1f}\n",
                               Tested, Failed, Skipped.size(), Screens, BadLines.size(), KnownLines.size(), Took) + Lines;
            for (const auto& L : Skipped) Written += "skipped " + L + "\n";
            for (const auto& [L, At] : BadLines) Written += "LAYOUT " + L + "\n       at " + At + "\n";
            for (const auto& [L, At] : KnownLines) Written += "known " + L + "\n       at " + At + "\n";
            for (const auto& C : Captures) Written += "capture " + C + "\n";
        }

        const CliOptions& O;
        fs::path Out;
        UiTests::Screen Wanted, FlowScreen;
        float Loaded = 0;
        ShellUi::ShellState* S = nullptr;
        LoadGamePanel* P = nullptr;
        ImGuiTestEngine* Engine = nullptr;
        double Began = 0, Took = 0;
        int Begun = 0, RestartCount = 0, CloseCount = 0, Screens = 0, LayoutFailures = 0, Tested = 0, Failed = 0;
        std::string InstallPath, InstallGame, DialogAnswer, CaptureName, CaptureNow, Written, SeenText;
        bool Looked = false, WantText = false;
        std::mutex OpenedLock;
        std::vector<std::string> Opened, Skipped, Captures;
        std::map<std::string, std::string> BadLines, KnownLines;   // -> the screens it is on
        std::vector<UiTests::Finding> Marks;
        std::vector<ImGuiTest*> Captured;
        ComPtr<ID3D11Texture2D> Last;
    };
}

std::string UiTests::Screen::Name() const
{
    return std::format("{}x{}{}", Width, Height, Scale == 1.0f ? std::string() : std::format(" font x{}", Scale));
}

bool UiTests::WaitFor(ImGuiTestContext* Ctx, double Seconds, const std::function<bool()>& Done)
{
    const double Until = Now() + Seconds;
    while (!Ctx->IsError() && Now() < Until)
    {
        if (Done()) return true;
        Ctx->Yield();
    }
    return Done();
}

bool UiTests::IsRun(int argc, char** argv)
{
    // the subcommand comes first or after shared options; never a file of that name (the parser has the last word)
    for (int I = 1; I < argc; I++)
        if (std::string(argv[I]) == "ui-test") return true;
    return false;
}

void UiTests::Isolate()
{
    std::error_code Ec;
    // the folders of runs that crashed
    for (const auto& E : fs::directory_iterator(fs::temp_directory_path(Ec), Ec))
    {
        unsigned long Pid = 0;
        if (swscanf_s(E.path().filename().c_str(), L"graywolf-ui-test-%lu", &Pid) != 1) continue;
        const HANDLE Alive = OpenProcess(SYNCHRONIZE, FALSE, Pid);
        if (Alive) CloseHandle(Alive);
        else if (std::error_code Left; GetLastError() == ERROR_INVALID_PARAMETER) fs::remove_all(E.path(), Left);
    }
    RunFolder = fs::temp_directory_path(Ec) / std::format("graywolf-ui-test-{}", GetCurrentProcessId());
    fs::create_directories(RunFolder / "temp", Ec);
    SettingsManager::UseFolder(RunFolder.string());
    _wputenv_s(L"TMP", (RunFolder / "temp").c_str());
    _wputenv_s(L"TEMP", (RunFolder / "temp").c_str());
    SetEnvironmentVariableW(L"GRAYWOLF_SYSTEM_TEMP", nullptr);
    SetEnvironmentVariableW(L"GRAYWOLF_OFFLINE_IMAGES", L"1");
    SetEnvironmentVariableW(L"GRAYWOLF_NO_UPDATE", L"1");
}

int UiTests::Run(const CliOptions& Options)
{
    Screen Flows;
    if (sscanf_s(Options.UiGridSize.c_str(), "%dx%d", &Flows.Width, &Flows.Height) != 2 || Flows.Width < 640 || Flows.Height < 480)
    {
        CliReport(Options, "result=error\nerror=--size is WxH\n");
        return 2;
    }
    if (RunFolder.empty())   // reached another way than Isolate: the user's settings would be used
    {
        CliReport(Options, "result=error\nerror=not isolated\n");
        return 2;
    }
    WraithX::InitializeAPI();
    Runner R(Options, Flows);
    R.Unfinished("none yet");
    UiAsync::SetStandIn({ [&R](const std::string&) { return R.Answer(); }, [&R](const std::string& Target) { R.WasOpened(Target); } });
    const bool Ran = RunImGuiShell("", nullptr, nullptr, &R);
    UiAsync::SetStandIn({});
    const bool Ok = Ran && R.Ok();
    CliReport(Options, std::format("result={}\n{}", Ok ? "ok" : "error", R.Report()));
    std::error_code Ec;
    fs::remove_all(RunFolder, Ec);
    return Ok ? 0 : 5;
}

#endif
