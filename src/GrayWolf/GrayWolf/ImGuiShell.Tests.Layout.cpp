#include "stdafx.h"

// ui-test's layout checks: what ImGui drew this frame, measured. Few false alarms come before catching
// everything, so each looks only at what it can be sure of:
//   clipped    a button's label or a combo's choice wider than its field, a window's or a fixed table column's content wider than it
//   cut        an item running out of its window or column on the side, or below one that does not scroll
//   overlap    two items one over the other (not those made to: AllowOverlap)
//   buttons    a dialog's last row of two buttons or more not centred
//   heights    neighbouring buttons of a row of different heights
//   empty      a dialog with nothing in it
//   offscreen  a window reaching out of the screen
// Not seen: text drawn straight into a draw list, a text too long for its input field, plain text under an item.
#include "UiTest.h"

#ifdef GW_UI_TESTS

#include "UiTest.Internal.h"
#include "ImGuiDialogs.h"      // CutCombos

#include "imgui_internal.h"

#include <algorithm>
#include <format>
#include <functional>

namespace
{
    using UiTests::Finding;

    struct Item
    {
        ImGuiTestItemInfo I;
        std::string Label;    // shown: what is before "##", 31 characters at most
        bool Button = false;  // a button by its label, its height and what it does not do
        const ImGuiTable* Table = nullptr;   // the one it is in
    };

    std::string Shown(const char* Label)
    {
        std::string S = Label;
        if (const size_t At = S.find("##"); At != std::string::npos) S.resize(At);
        while (!S.empty() && S.back() == '#') S.pop_back();   // cut in the middle of it
        return S;
    }

    std::string WindowName(const ImGuiWindow* W)
    {
        const ImGuiWindow* R = W;
        while ((R->Flags & ImGuiWindowFlags_ChildWindow) && !R->DockIsActive && R->ParentWindow) R = R->ParentWindow;
        std::string S = R->Name;
        if (const size_t At = S.find("###"); At != std::string::npos) S = S.substr(At + 3);
        return S;
    }

    const ImGuiTable* TableOf(const ImGuiTestItemInfo& I)
    {
        ImGuiContext& G = *ImGui::GetCurrentContext();
        for (int N = 0; N < G.Tables.GetMapSize(); N++)
            if (const ImGuiTable* T = G.Tables.TryGetMapData(N);
                T && T->LastFrameActive >= G.FrameCount - 1 && T->InnerWindow == I.Window && T->OuterRect.Overlaps(I.RectFull)) return T;
        return nullptr;
    }

    bool InHeader(const Item& It) { return It.Table && It.I.RectFull.Min.y < It.Table->OuterRect.Min.y + ImGui::GetFontSize(); }

    // a table's row to click across its columns, with the row's box or button on it
    bool RowOver(const Item& X, const Item& Y)
    {
        return X.Table && X.Table == Y.Table && X.I.RectFull.GetWidth() > Y.I.RectFull.GetWidth() * 3 && X.I.RectFull.Contains(Y.I.RectFull.GetCenter());
    }

    bool IsDialog(const ImGuiWindow* W) { return (W->Flags & ImGuiWindowFlags_Modal) != 0; }

    bool FrameParts(const ImGuiWindow* W, ImGuiID Id)   // the scrollbars and the resize grips
    {
        ImGuiWindow* M = const_cast<ImGuiWindow*>(W);
        for (int N = 0; N < 2; N++)
            if (Id == ImGui::GetWindowScrollbarID(M, (ImGuiAxis)N)) return true;
        for (int N = 0; N < 4; N++)
            if (Id == ImGui::GetWindowResizeCornerID(M, N) || Id == ImGui::GetWindowResizeBorderID(M, (ImGuiDir)N)) return true;
        return false;
    }

    std::string Name(const Item& It)
    {
        if (!It.Label.empty()) return "\"" + It.Label + "\"";
        return std::string("item ") + (It.I.DebugLabel[0] ? It.I.DebugLabel : std::format("0x{:08X}", It.I.ID).c_str());
    }

    float LabelWidth(const Item& It)
    {
        // at the window's font: a title's or a small one's own size is not known here
        ImFont* Font = ImGui::GetFont();
        return Font->CalcTextSizeA(ImGui::GetStyle().FontSizeBase * It.I.Window->FontWindowScale, FLT_MAX, 0.0f, It.Label.c_str()).x;
    }

    void CheckWindow(ImGuiWindow* W, std::vector<Finding>& Out)
    {
        const std::string In = WindowName(W);
        const ImRect Inner = W->InnerRect;
        const bool Tip = (W->Flags & ImGuiWindowFlags_Tooltip) != 0;
        if (W->ScrollMax.x > 1.0f && !(W->Flags & (ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysHorizontalScrollbar)))
            Out.push_back({ "clipped", In, std::format("its content is {:.0f} px wider than it", W->ScrollMax.x),
                            ImVec2(Inner.Max.x - 12, Inner.Min.y), Inner.Max });
        if (W->ScrollMax.y > 1.0f && (W->Flags & ImGuiWindowFlags_NoScrollbar) && !(W->Flags & ImGuiWindowFlags_MenuBar))
            Out.push_back({ "clipped", In, std::format("its content is {:.0f} px taller than it and it does not scroll", W->ScrollMax.y),
                            ImVec2(Inner.Min.x, Inner.Max.y - 12), Inner.Max });
        const ImGuiViewport* V = ImGui::GetMainViewport();
        const ImRect View(V->Pos, ImVec2(V->Pos.x + V->Size.x, V->Pos.y + V->Size.y));
        const bool Child = (W->Flags & ImGuiWindowFlags_ChildWindow) && !W->DockIsActive;
        if (const ImRect R = W->Rect(); !Child && !Tip && (R.Min.x < View.Min.x - 1 || R.Min.y < View.Min.y - 1 || R.Max.x > View.Max.x + 1 || R.Max.y > View.Max.y + 1))
            Out.push_back({ "offscreen", In, std::format("it reaches out of the screen ({:.0f},{:.0f} to {:.0f},{:.0f})", R.Min.x, R.Min.y, R.Max.x, R.Max.y),
                            R.Min, R.Max });
    }

    void CheckTables(std::vector<Finding>& Out)
    {
        ImGuiContext& G = *ImGui::GetCurrentContext();
        for (int N = 0; N < G.Tables.GetMapSize(); N++)
        {
            ImGuiTable* T = G.Tables.TryGetMapData(N);
            if (!T || T->LastFrameActive < G.FrameCount - 1 || !T->OuterWindow || (T->Flags & (ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX))) continue;
            for (int C = 0; C < T->ColumnsCount; C++)
            {
                const ImGuiTableColumn& Col = T->Columns[C];
                if (!Col.IsVisibleX) continue;
                const float Over = std::max(Col.ContentMaxXUnfrozen, Col.ContentMaxXFrozen) - Col.WorkMaxX;
                if (Over > 1.5f)
                    Out.push_back({ "clipped", WindowName(T->OuterWindow), std::format("column {} of a table is {:.0f} px too narrow for its content", C + 1, Over),
                                    ImVec2(Col.ClipRect.Min.x, T->OuterRect.Min.y), ImVec2(Col.ClipRect.Max.x, T->OuterRect.Max.y) });
            }
        }
    }

    void CheckItems(ImGuiWindow* Root, const std::vector<Item>& Items, std::vector<Finding>& Out)
    {
        const ImGuiStyle& St = ImGui::GetStyle();
        const std::string In = WindowName(Root);
        for (const Item& It : Items)
        {
            const ImRect& R = It.I.RectFull;
            const ImRect& C = It.I.RectClipped;
            if (C.GetWidth() <= 0 || C.GetHeight() <= 0) continue;   // scrolled away
            if (It.Button)
                if (const float Over = LabelWidth(It) - (R.GetWidth() - 2.0f); Over > 0)
                    Out.push_back({ "clipped", In, std::format("the button {} is {:.0f} px too narrow for its label", Name(It), Over), R.Min, R.Max });
            const ImGuiWindow* W = It.I.Window;
            // a column the user can widen cuts what is in it on purpose
            if (It.Table && (It.Table->Flags & (ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX))) continue;
            const bool ScrollsX = (W->Flags & ImGuiWindowFlags_HorizontalScrollbar) != 0;
            if (const float Lost = R.GetWidth() - C.GetWidth(); !ScrollsX && Lost > 1.5f && It.I.NavLayer == ImGuiNavLayer_Main)
                Out.push_back({ "cut", In, std::format("{} loses {:.0f} px on the side", Name(It), Lost), R.Min, R.Max });
            else if (const float Low = R.Max.y - W->InnerRect.Max.y; Low > 1.5f && W->ScrollMax.y <= 0.0f && !(W->Flags & ImGuiWindowFlags_ChildWindow))
                Out.push_back({ "cut", In, std::format("{} loses {:.0f} px at the bottom", Name(It), Low), R.Min, R.Max });
        }
        for (size_t A = 0; A < Items.size(); A++)
            for (size_t B = A + 1; B < Items.size(); B++)
            {
                const Item &X = Items[A], &Y = Items[B];
                if (X.I.Window != Y.I.Window || ((X.I.ItemFlags | Y.I.ItemFlags) & ImGuiItemFlags_AllowOverlap)) continue;
                if (InHeader(X) || InHeader(Y) || RowOver(X, Y) || RowOver(Y, X)) continue;
                ImRect R = X.I.RectClipped;
                if (!R.Overlaps(Y.I.RectClipped)) continue;
                R.ClipWith(Y.I.RectClipped);
                // rows of a list touch by their spacing: more than that both ways
                if (R.GetWidth() <= St.ItemSpacing.x + 1 || R.GetHeight() <= St.ItemSpacing.y + 1) continue;
                Out.push_back({ "overlap", In, std::format("{} and {} are one over the other", Name(X), Name(Y)), R.Min, R.Max });
            }

        std::vector<const Item*> Buttons;
        for (const Item& It : Items)
            if (It.Button && !InHeader(It) && It.I.RectClipped.GetHeight() > 0) Buttons.push_back(&It);
        for (const Item* A : Buttons)
            for (const Item* B : Buttons)
            {
                const ImRect &X = A->I.RectFull, &Y = B->I.RectFull;
                const float Gap = Y.Min.x - X.Max.x;
                if (A == B || A->I.Window != B->I.Window || Gap < 0 || Gap > St.ItemSpacing.x * 1.5f) continue;
                const bool SameRow = std::min(X.Max.y, Y.Max.y) - std::max(X.Min.y, Y.Min.y) > std::min(X.GetHeight(), Y.GetHeight()) * 0.5f;
                if (SameRow && std::abs(X.GetHeight() - Y.GetHeight()) > 1.0f)
                    Out.push_back({ "heights", In, std::format("{} is {:.0f} px tall beside {}, {:.0f} px", Name(*A), X.GetHeight(), Name(*B), Y.GetHeight()),
                                    ImVec2(X.Min.x, std::min(X.Min.y, Y.Min.y)), ImVec2(Y.Max.x, std::max(X.Max.y, Y.Max.y)) });
            }

        if (!IsDialog(Root)) return;
        if (Items.empty() || Root->ContentSize.y < ImGui::GetFontSize())
        {
            Out.push_back({ "empty", In, "the dialog has nothing in it", Root->Pos, ImVec2(Root->Pos.x + Root->Size.x, Root->Pos.y + Root->Size.y) });
            return;
        }
        // the lowest row, when it is buttons alone: a dialog's choices are in its middle
        float Lowest = -FLT_MAX;
        for (const Item& It : Items) Lowest = std::max(Lowest, It.I.RectFull.Max.y);
        float Left = FLT_MAX, Right = -FLT_MAX;
        int Count = 0;
        ImRect Row(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (const Item& It : Items)
        {
            if (It.I.RectFull.Max.y < Lowest - 2.0f) continue;
            if (!It.Button || It.I.Window != Root) return;
            Left = std::min(Left, It.I.RectFull.Min.x);
            Right = std::max(Right, It.I.RectFull.Max.x);
            Row.Add(It.I.RectFull);
            Count++;
        }
        const float Before = Left - Root->Pos.x, After = Root->Pos.x + Root->Size.x - Right;
        if (Count >= 2 && std::abs(Before - After) > 2.0f)
            Out.push_back({ "buttons", In, std::format("its buttons are off centre: {:.0f} px on their left, {:.0f} on their right", Before, After), Row.Min, Row.Max });
    }
}

std::vector<UiTests::Finding> UiTests::CheckLayout(ImGuiTestContext* Ctx)
{
    std::vector<Finding> Out;
    ImGuiContext& G = *Ctx->UiContext;
    Ctx->MouseMoveToPos(ImVec2(1, 1));   // no tooltip, no hovered row
    Ctx->Yield(2);
    std::vector<ImGuiWindow*> Windows, Roots;
    for (ImGuiWindow* W : G.Windows)
    {
        if (!W->WasActive || W->Hidden || W->SkipItems || (W->Flags & ImGuiWindowFlags_Tooltip) || (W->Flags & ImGuiWindowFlags_DockNodeHost)) continue;
        Windows.push_back(W);
        // (the window the docked ones are in would gather theirs again)
        const bool Host = W->DockNodeAsHost || std::string_view(W->Name).starts_with("WindowOverViewport");
        if (!Host && (!(W->Flags & ImGuiWindowFlags_ChildWindow) || W->DockIsActive)) Roots.push_back(W);
    }
    for (ImGuiWindow* W : Windows) CheckWindow(W, Out);
    CheckTables(Out);
    for (const CutCombo& C : CutCombos())
        Out.push_back({ "clipped", C.Window, std::format("the choice \"{}\" is {:.0f} px too long for its field", C.Text, C.Over),
                        ImVec2(C.Left, C.Top), ImVec2(C.Right, C.Bottom) });
    for (ImGuiWindow* W : Roots)
    {
        ImGuiTestItemList List;
        Ctx->GatherItems(&List, ImGuiTestRef(W->ID));
        std::vector<Item> Items;
        for (const ImGuiTestItemInfo& I : List)
        {
            if (!I.Window || FrameParts(I.Window, I.ID)) continue;
            Item It{ I, Shown(I.DebugLabel) };
            It.Table = TableOf(I);
            const float H = I.RectFull.GetHeight(), Line = ImGui::GetStyle().FontSizeBase;
            constexpr ImGuiItemStatusFlags Others = ImGuiItemStatusFlags_Openable | ImGuiItemStatusFlags_Checkable | ImGuiItemStatusFlags_Inputable;
            It.Button = !It.Label.empty() && !(I.StatusFlags & Others) && H >= Line - 1 && H < Line * 3.5f;
            Items.push_back(It);
        }
        CheckItems(W, Items, Out);
    }
    return Out;
}

namespace
{
    // One check: Draw(true) breaks its window, Draw(false) is the same window put right. The window is "Broken".
    struct Proof
    {
        const char* Check;
        void (*Draw)(bool Bad);
    };

    void Dialog(ImGuiWindowFlags Flags, const ImVec2& Size, const std::function<void()>& Body)
    {
        if (!ImGui::IsPopupOpen("Broken")) ImGui::OpenPopup("Broken");
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(Size);
        if (!ImGui::BeginPopupModal("Broken", nullptr, Flags)) return;
        Body();
        ImGui::EndPopup();
    }

    void Window(const ImVec2& Pos, ImGuiWindowFlags Flags, const std::function<void()>& Body)
    {
        ImGui::SetNextWindowPos(Pos);
        ImGui::SetNextWindowSize(ImVec2(320, 200));
        ImGui::Begin("Broken", nullptr, Flags | ImGuiWindowFlags_NoDocking);
        Body();
        ImGui::End();
    }

    const Proof Proofs[] = {
        // the restart question as it was before its buttons were centred
        { "buttons", [](bool Bad) {
            Dialog(ImGuiWindowFlags_AlwaysAutoResize, ImVec2(0, 0), [Bad] {
                ImGui::TextUnformatted("GrayWolf has to restart to use the new temporary files folder. Restart now?");
                const ImVec2 Size(ImGui::GetFontSize() * 9.0f, 0);
                if (!Bad) ImGui::SetCursorPosX((ImGui::GetWindowWidth() - Size.x * 2 - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
                ImGui::Button("Restart now", Size);
                ImGui::SameLine();
                ImGui::Button("Later", Size);
            });
        } },
        { "empty", [](bool Bad) {
            Dialog(0, ImVec2(300, 150), [Bad] { if (!Bad) { ImGui::TextUnformatted("Done"); ImGui::Button("Close"); } });
        } },
        { "clipped", [](bool Bad) {   // a button's label
            Window(ImVec2(200, 200), 0, [Bad] { ImGui::Button("Open the export folder", ImVec2(Bad ? 60.0f : 0.0f, 0)); });
        } },
        { "clipped", [](bool Bad) {   // a combo's choice
            Window(ImVec2(200, 200), 0, [Bad] {
                ImGui::SetNextItemWidth(Bad ? 80.0f : 280.0f);
                if (BeginValueCombo("##format", "Cast + Blender script")) ImGui::EndCombo();
            });
        } },
        { "clipped", [](bool Bad) {   // plain text past the window's side
            Window(ImVec2(200, 200), 0, [Bad] {
                if (!Bad) ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted("The downloads folder cannot be used: its drive is not there, and nothing was moved");
                if (!Bad) ImGui::PopTextWrapPos();
            });
        } },
        { "clipped", [](bool Bad) {   // plain text past its column
            Window(ImVec2(200, 200), 0, [Bad] {
                if (!ImGui::BeginTable("t", 2)) return;
                ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthFixed, Bad ? 40.0f : 150.0f);
                ImGui::TableSetupColumn("b");
                ImGui::TableNextColumn(); ImGui::TextUnformatted("Temporary files");
                ImGui::TableNextColumn(); ImGui::TextUnformatted("x");
                ImGui::EndTable();
            });
        } },
        { "cut", [](bool Bad) {
            Window(ImVec2(200, 200), 0, [Bad] {
                ImGui::SetCursorPosX(Bad ? 260.0f : 100.0f);
                ImGui::Button("Use default", ImVec2(120, 0));
            });
        } },
        { "cut", [](bool Bad) {   // below a window that does not scroll
            Window(ImVec2(200, 200), ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse, [Bad] {
                const ImVec2 At = ImGui::GetCursorPos();
                ImGui::SetCursorPosY(Bad ? 190.0f : 100.0f);
                ImGui::Button("Export", ImVec2(120, 0));
                if (Bad) ImGui::GetCurrentWindow()->DC.CursorMaxPos = ImGui::GetWindowPos();   // as a fixed bar's items do
                ImGui::SetCursorPos(At);
                ImGui::Dummy(ImVec2(1, 1));
            });
        } },
        { "overlap", [](bool Bad) {
            Window(ImVec2(200, 200), 0, [Bad] {
                const ImVec2 At = ImGui::GetCursorPos();
                ImGui::Button("Export", ImVec2(120, 40));
                ImGui::SetCursorPos(ImVec2(At.x + (Bad ? 60.0f : 140.0f), At.y));
                ImGui::Button("Cancel", ImVec2(100, 40));
            });
        } },
        { "heights", [](bool Bad) {
            Window(ImVec2(200, 200), 0, [Bad] {
                ImGui::Button("Export");
                ImGui::SameLine();
                if (Bad) ImGui::SmallButton("Cancel");
                else ImGui::Button("Cancel");
            });
        } },
        { "offscreen", [](bool Bad) {
            Window(ImVec2(Bad ? -80.0f : 200.0f, 200), 0, [] { ImGui::TextUnformatted("Folders"); });
        } },
    };
}

void UiTests::AddChecks(ImGuiTestEngine* Engine)
{
    static std::vector<std::string> Names;   // the engine keeps the pointer
    Names.reserve(std::size(Proofs));
    for (size_t N = 0; N < std::size(Proofs); N++)
    {
        Names.push_back(std::format("{}-{}", N + 1, Proofs[N].Check));
        ImGuiTest* T = IM_REGISTER_TEST(Engine, "checks", Names.back().c_str());
        T->ArgVariant = (int)N;
        T->GuiFunc = [](ImGuiTestContext* Ctx) { Proofs[Ctx->Test->ArgVariant].Draw(Ctx->GenericVars.Bool1); };
        T->TestFunc = [](ImGuiTestContext* Ctx) {
            for (const bool Bad : { true, false })
            {
                Ctx->GenericVars.Bool1 = Bad;
                Ctx->Yield(4);
                std::string Said;
                bool Seen = false;
                for (const auto& F : CheckLayout(Ctx))
                    if (F.Window == "Broken")
                    {
                        Said += F.Check + ": " + F.What + "; ";
                        Seen |= F.Check == Proofs[Ctx->Test->ArgVariant].Check;
                    }
                Ctx->LogInfo("%s: %s", Bad ? "broken" : "put right", Said.c_str());
                if (Bad) IM_CHECK(Seen);
                else IM_CHECK_STR_EQ(Said.c_str(), "");
            }
        };
    }
}

// A finding the user has decided to keep, listed in the report and no failure: none today. A line here is a
// check, a window, a piece of the finding's words, the pixels it has now (0: any; worse fails) and why.
const char* UiTests::Known(const Finding& F)
{
    struct Entry { const char *Check, *Window, *What; float Px; const char* Why; };
    static const std::vector<Entry> Kept = {};
    float Px = 0;
    if (const size_t At = F.What.find(" px "); At != std::string::npos)
        if (const size_t From = F.What.rfind(' ', At - 1); From != std::string::npos) Px = std::strtof(F.What.c_str() + From, nullptr);
    for (const Entry& E : Kept)
        if (F.Check == E.Check && F.Window.starts_with(E.Window) && F.What.find(E.What) != std::string::npos && (E.Px == 0 || Px <= E.Px + 1)) return E.Why;
    return nullptr;
}

#endif
