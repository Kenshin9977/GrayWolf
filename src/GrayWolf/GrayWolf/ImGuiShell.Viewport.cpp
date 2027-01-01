#include "stdafx.h"

// The Viewport: what the selection loads (LoadSelection, LoadMerged) and how it is shown, one view per
// asset kind (the 3D view for models, maps and an anim's model; the image, audio and effect views).
#include "ImGuiShell.Internal.h"
#include "AppLog.h"           // timed steps
#include "ExportNaming.h"      // CharacterBaseName
#include "CastReader.h"        // ReadAnimClip
#include "SkeletalPreview.h"   // EvaluateSkeletonPose / SkinPreviewGeometry
#include "ImGuiDialogs.h"      // ContainsNoCase
#include "PickList.h"          // the camo list
#include "SettingsManager.h"   // the screenshot's scale, the lighting
#include "ImGuiBlender.h"      // a map's Open in Blender
#include "UiAsync.h"
#include "ImGuiTheme.h"        // the title font, icons
#include "GameBadges.h"        // the game's icon in the header
#include "PreviewEnvironmentUi.h"   // the environment's settings

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <thread>
#include <unordered_map>

using Microsoft::WRL::ComPtr;

namespace ShellUi
{
    // a rig read off the UI thread (LoadAnimRig): the thread's until Done, then the UI's
    struct AnimRigLoad
    {
        std::vector<std::string> Paths;
        PreviewGeometry Bind;
        GpuMesh Mesh;
        std::vector<int> SkinBones;
        float Center[3] = {};
        bool Ok = false;
        std::atomic<bool> Done{ false };
    };

    namespace
    {
        GpuMesh BuildGpuMesh(ID3D11Device* Dev, const PreviewGeometry& Geo) { return UploadPreviewMesh(Dev, Geo); }

        // the model filling the view (a map keeps its own framing, FramePreviewForTurn)
        void FitCamera(ViewportState& V)
        {
            auto& F = V.Fitted;
            F.Kept = FitPreviewCamera(V.Mesh, V.Yaw, V.Pitch, V.ViewAspect, V.DistScale, V.Pan);
            F.Aspect = V.ViewAspect; F.Yaw = V.Yaw; F.Pitch = V.Pitch; F.DistScale = V.DistScale; F.Pan = V.Pan;
        }

        // Rebuilds only M's vertex buffer from freshly-skinned Pos/Nrm (ranges, SRVs and framing stay from
        // the bind-pose build): called every displayed frame during playback. Vertex count/topology must
        // match the original build; a mismatch is a no-op.
        void UpdateGpuMeshVertices(ID3D11Device* Dev, GpuMesh& M, const std::vector<float>& Pos, const std::vector<float>& Nrm, const std::vector<float>& UV)
        {
            const UINT VertexCount = (UINT)(Pos.size() / 3);
            if (VertexCount == 0 || VertexCount != M.VertexCount || Nrm.size() != Pos.size() || UV.size() != VertexCount * 2) return;
            const std::vector<float> Vtx = InterleavePreviewVertices(Pos, Nrm, UV);
            D3D11_BUFFER_DESC Bd{}; Bd.ByteWidth = (UINT)(Vtx.size() * sizeof(float)); Bd.Usage = D3D11_USAGE_IMMUTABLE; Bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA Sd{}; Sd.pSysMem = Vtx.data();
            ComPtr<ID3D11Buffer> NewVB;
            if (SUCCEEDED(Dev->CreateBuffer(&Bd, &Sd, &NewVB))) M.VB = NewVB;
        }

        // Models and maps are built by Loader off the UI thread: a click moves the selection at once,
        // the previous model stays up, dimmed, until the new one is ready (see the Viewport panel).
        void RequestMesh(ViewportState& V, const std::string& Key, PreviewLoader::Job Build)
        {
            GpuMesh Cached;
            if (V.Loader.Request(Key, std::move(Build), Cached)) { V.Mesh = std::move(Cached); ShowMesh(V); }
        }

        void RequestModels(ShellState& S, const std::vector<std::string>& Paths)
        {
            ViewportState& V = S.Viewport;
            V.Drawn = Paths;
            V.Fit.reset(), V.JoinError.clear();
            if (Paths.size() > 1)
            {
                V.Fit = std::make_shared<ViewportState::Together>();
                UiAsync::Run("do the models fit", [Fit = V.Fit, Paths] { Fit->R = ModelAssembly::Check(Paths); Fit->Done = true; });
            }
            std::string Key = "models";
            for (const auto& P : Paths)
            {
                Key += "|" + P;
                // written again in another camo: another model (its description says which)
                std::error_code Ec;
                const auto At = std::filesystem::last_write_time(Materials::SidecarPath(P), Ec);
                if (!Ec) Key += "@" + std::to_string(At.time_since_epoch().count());
            }
            ComPtr<ID3D11Device> D = S.Dev;
            RequestMesh(S.Viewport, Key, [D, Paths](const std::function<bool()>& Cancelled) {
                PreviewGeometry Geo;
                return LoadPreviewGeometry(Paths, Geo, Cancelled) ? BuildGpuMesh(D.Get(), Geo) : GpuMesh{};
            });
        }

        // Dims the viewport and spins an arc over it while Loader builds the selected model.
        void DrawLoadingOverlay(ImVec2 Min, ImVec2 Max)
        {
            ImDrawList* DL = ImGui::GetWindowDrawList();
            DL->AddRectFilled(Min, Max, IM_COL32(12, 12, 14, 150));
            const ImVec2 C((Min.x + Max.x) * 0.5f, (Min.y + Max.y) * 0.5f);
            const float R = ImGui::GetFontSize() * 1.1f, T = (float)ImGui::GetTime() * 6.0f;
            DL->PathArcTo(C, R, T, T + 4.2f, 32);
            DL->PathStroke(IM_COL32(245, 165, 36, 230), 0, 3.0f);
            const char* Text = "Loading\xE2\x80\xA6";
            const ImVec2 Ts = ImGui::CalcTextSize(Text);
            DL->AddText(ImVec2(C.x - Ts.x * 0.5f, C.y + R + 8.0f), IM_COL32(220, 220, 225, 255), Text);
        }

        // Which listed body wears the piece of this name: a whole character's .parts.json names it (its row; -1: none
        // listed), read again when the list changes
        int WornBy(const ShellState& S, const std::string& Name)
        {
            static uint64_t Version = UINT64_MAX;
            static std::unordered_map<std::string, std::string> BodyOf;   // piece -> body
            const auto& Models = S.Catalog.Models;
            if (std::exchange(Version, S.Catalog.ModelsVersion) != S.Catalog.ModelsVersion)
            {
                BodyOf.clear();
                for (const Item& M : Models)
                    if (M.Kind == 0 && ModelWhole::Bare(M.Name).ends_with(ModelWhole::Suffix))
                    {
                        const ModelWhole::Parts P = ModelWhole::Read(M.Path);
                        for (const auto& Piece : P.Pieces) BodyOf.try_emplace(ExportNaming::Lower(Piece), ExportNaming::Lower(P.Model));
                    }
            }
            const auto It = BodyOf.find(ExportNaming::Lower(ModelWhole::Bare(Name)));
            if (It == BodyOf.end()) return -1;
            for (int k = 0; k < (int)Models.size(); k++)
                if (Models[k].Kind == 0 && ExportNaming::Lower(ModelWhole::Bare(Models[k].Name)) == It->second) return k;
            return -1;
        }

        // The row of the file drawn, which the numbers are of: the whole character's when it is shown
        const Item& ShownItem(const ShellState& S)
        {
            const Item& Sel = S.Catalog.Models[S.Selected];
            if (Sel.Kind == 0 && !S.Viewport.ShownPath.empty() && S.Viewport.ShownPath != Sel.Path)
                for (const Item& M : S.Catalog.Models)
                    if (M.Path == S.Viewport.ShownPath) return M;
            return Sel;
        }

        // The selected model: the whole character when its export wrote one (unless BodyAlone), else the files that
        // share its base name (a body, its head), each model once
        void ShowModel(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            const auto& Models = S.Catalog.Models;
            const Item& Sel = Models[S.Selected];
            V.WholePath = ModelWhole::FileOf(Sel.Path, Sel.Name);
            V.Whole = V.WholePath.empty() ? ModelWhole::Parts{} : ModelWhole::Read(V.WholePath);
            V.ModelNote.clear();
            if (!V.WholePath.empty() && !V.BodyAlone)
            {
                V.ShownPath = V.WholePath;
                RequestModels(S, { V.WholePath });
                return;
            }
            const std::string Base = ExportNaming::CharacterBaseName(Sel.Name);
            std::vector<ModelWhole::File> Files;
            for (int k = 0; k < (int)Models.size(); k++)
                if (Models[k].Kind == 0 && ExportNaming::CharacterBaseName(Models[k].Name) == Base)
                {
                    const bool Body = Models[k].Name.find("_body") != std::string::npos || Models[k].Name.find("_torso") != std::string::npos;
                    Files.insert(Body ? Files.begin() : Files.end(), { Models[k].Path, Models[k].Name, Models[k].Root, k });
                }
            Files = ModelWhole::OnePerModel(Files, { Sel.Path, Sel.Name, Sel.Root, S.Selected });
            std::vector<std::string> Paths;
            for (const auto& F : Files) Paths.push_back(F.Path);
            if (Paths.empty()) Paths.push_back(Sel.Path);
            V.ShownPath = Sel.Path;
            if (Paths.size() == 1) V.ModelNote = ModelWhole::Hint(Sel.Name);
            RequestModels(S, Paths);
        }

        // What the models drawn together are written as: the one file that holds what is shown, or why there is none.
        // True when they fit one skeleton (that file, not one of them, is what goes to Blender)
        bool DrawTogether(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            const auto Say = [](const std::string& Text) {
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::Muted);
                ImGui::TextWrapped("%s", Text.c_str());
                ImGui::PopStyleColor();
            };
            const auto Names = [](const std::vector<std::string>& All) {
                std::string Out;
                for (const auto& N : All) Out += (Out.empty() ? "" : ", ") + N;
                return Out;
            };
            if (V.Saving && V.Saving->Done)
            {
                const auto R = std::exchange(V.Saving, nullptr)->R;
                V.JoinError = R.File.empty() ? "Not saved: " + R.Error : std::string();
                if (!R.File.empty())
                {
                    const std::string& Root = S.Catalog.Models[S.Selected].Root;   // "<folder listed>|<its first level>"
                    S.Catalog.AddFolder(Root.substr(0, Root.find('|')));
                    S.SelectPath = R.File;
                }
            }
            if (!V.Fit || !V.Fit->Done)
            {
                Say(std::to_string(V.Drawn.size()) + " models shown together.");
                return true;
            }
            const auto& R = V.Fit->R;
            if (R.Pieces.empty())
            {
                Say(std::to_string(V.Drawn.size()) + " models shown together, each its own file: " + R.Error + ".");
                return false;
            }
            Say("Shown together: " + R.Body + " with " + Names(R.Pieces) + " on its skeleton.");
            if (!R.Apart.empty()) Say("Not part of it, each its own file: " + Names(R.Apart) + ".");
            if (S.PreviewShown)
            {
                Say("Export writes each model, and this whole as one file to open in Blender.");
                return true;
            }
            if (std::any_of(V.Drawn.begin(), V.Drawn.end(), IsPreview))
            {
                Say("These are previews: open their game in Extract to export them, as one file too.");
                return true;
            }
            ImGui::BeginDisabled(V.Saving != nullptr || !S.SelectPath.empty());
            if (ImGui::Button(V.Saving ? "Saving\xE2\x80\xA6###saveone" : "Save as one file###saveone"))
            {
                V.Saving = std::make_shared<ViewportState::Together>();
                UiAsync::Run("models as one file", [Out = V.Saving, Paths = V.Drawn] { Out->R = ModelAssembly::WriteFromFiles(Paths); Out->Done = true; });
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Writes what is shown as one Cast file beside %s,\nwith its script to open it in Blender.", R.Body.c_str());
            if (!V.JoinError.empty()) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "%s", V.JoinError.c_str());
            return true;
        }

        // Whether what is drawn is a whole character, a body or a piece, in words, with the way to the other
        void DrawModelNote(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            const auto Say = [](const std::string& Text) {
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::Muted);
                ImGui::TextWrapped("%s", Text.c_str());
                ImGui::PopStyleColor();
            };
            const auto Pieces = [](size_t N) { return std::to_string(N) + (N == 1 ? " piece" : " pieces"); };
            if (!V.WholePath.empty())
            {
                Say(V.BodyAlone ? "The body alone, without the " + Pieces(V.Whole.Pieces.size()) + " it wears in the game."
                                : "The whole character: the body and the " + Pieces(V.Whole.Pieces.size()) + " it wears, in one file, " +
                                      std::filesystem::path(V.WholePath).filename().string() + ".");
                if (!V.Whole.Missing.empty()) Say("Not in it, found in no file read: " + Pieces(V.Whole.Missing.size()) + ".");
                if (ImGui::SmallButton(V.BodyAlone ? "Show the whole character" : "Show the body alone"))
                {
                    V.BodyAlone = !V.BodyAlone;
                    V.KeepCamera = true;
                    ShowModel(S);
                }
                return;
            }
            const Item& Sel = S.Catalog.Models[S.Selected];
            if (const int Body = WornBy(S, Sel.Name); Body >= 0)
            {
                const std::string Name = ModelWhole::Bare(S.Catalog.Models[Body].Name);
                Say("One piece of a character: " + Name + " wears it.");
                if (ImGui::SmallButton("Show the whole character"))
                {
                    S.MultiSel.clear();
                    LoadSelection(S, Body);
                    S.ScrollToSelected = true;
                }
            }
            else if (!V.ModelNote.empty()) Say(V.ModelNote);
        }

        // The selection's name as a title (the details toggle at its right), then its numbers, small.
        void DrawSelectionHeader(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            const Item& Sel = S.Catalog.Models[S.Selected];
            Theme::PushTitle();
            ImGui::TextUnformatted(Sel.Name.c_str());
            Theme::PopFont();
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()));
            if (Theme::IconButton("details", Theme::Icon::Info, "Show details: path, format, counts and sizes", V.ShowDetails))
            {
                V.ShowDetails = !V.ShowDetails;
                SettingsManager::SetSetting("viewport_details", V.ShowDetails ? "true" : "false");
            }
            Theme::PushSmall();
            // the game as its icon (its title on hover), then the numbers
            if (!Sel.Game.empty())
            {
                const float Side = ImGui::GetTextLineHeight();
                GameBadges::Draw(ImGui::GetWindowDrawList(), S.Dev.Get(), Sel.Game, ImGui::GetCursorScreenPos(), Side);
                ImGui::Dummy(ImVec2(Side, Side));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", GameBadges::Title(Sel.Game).c_str());
                ImGui::SameLine();
            }
            if ((Sel.Kind == 0 || Sel.Kind == 4) && V.Loader.Busy())
                ImGui::TextDisabled("Loading\xE2\x80\xA6  \xC2\xB7  %s", FormatSize(Sel.SizeBytes).c_str());
            else if ((Sel.Kind == 0 || Sel.Kind == 4) && V.Mesh.Valid)
                ImGui::TextDisabled("%u verts  \xC2\xB7  %u tris  \xC2\xB7  %u textures  \xC2\xB7  %s",
                    V.Mesh.VertexCount, V.Mesh.TriCount, V.Mesh.TexCount, FormatSize(ShownItem(S).SizeBytes).c_str());
            else if (Sel.Kind == 1 && V.ImageSRV) ImGui::TextDisabled("%d x %d  \xC2\xB7  %s", V.ImageW, V.ImageH, FormatSize(Sel.SizeBytes).c_str());
            else if (Sel.Kind == 2)             ImGui::TextDisabled("sound  \xC2\xB7  %s", FormatSize(Sel.SizeBytes).c_str());
            else if (Sel.Kind == 3)             ImGui::TextDisabled("animation  \xC2\xB7  %s", FormatSize(Sel.SizeBytes).c_str());
            else if (Sel.Kind == 5)             ImGui::TextDisabled("%s", V.FxPanel.Summary().c_str());
            else if (Sel.Kind == 6)             ImGui::TextDisabled("video  \xC2\xB7  %s  \xC2\xB7  %s", Sel.Format.c_str(), FormatSize(Sel.SizeBytes).c_str());
            Theme::PopFont();
            const bool Together = Sel.Kind == 0 && V.Drawn.size() > 1 && DrawTogether(S);
            if (Sel.Kind == 0 && V.Drawn.size() <= 1) DrawModelNote(S);
            // a map export, or a model's with its <model>_import.py: its .blend, or its import
            if (Sel.Kind == 4 || (Sel.Kind == 0 && !Together)) DrawOpenInBlender(ShownItem(S).Path);
            if (S.PreviewShown)
            {
                if (ImGui::Button("Export")) S.ExportPreview = true;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("This is a preview, in the temporary files.\nExport writes it to the export folder, in the formats chosen.");
            }
            ImGui::Spacing();
        }

        // The sidebar: every field the selection has, the raw numbers behind the header's line.
        void DrawDetails(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            const float Em = ImGui::GetFontSize();
            const Item& Sel = ShownItem(S);
            ImGui::SeparatorText("Details");
            {
                ImGui::TextDisabled("Path");     ImGui::SameLine(Em * 7.0f); ImGui::TextWrapped("%s", Sel.Path.c_str());
                ImGui::TextDisabled("Format");   ImGui::SameLine(Em * 7.0f); ImGui::Text("%s", Sel.Format.c_str());
                ImGui::TextDisabled("Size");     ImGui::SameLine(Em * 7.0f); ImGui::Text("%s (%lld bytes)", FormatSize(Sel.SizeBytes).c_str(), Sel.SizeBytes);
                if (Sel.Kind == 0) // model
                {
                    ImGui::TextDisabled("Bones");  ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Bones);
                    ImGui::TextDisabled("Meshes"); ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Meshes);
                    ImGui::TextDisabled("Materials");   ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Mats);
                    if (V.Mesh.Valid)
                    {
                        ImGui::TextDisabled("GPU verts");    ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", V.Mesh.VertexCount);
                        ImGui::TextDisabled("GPU tris");     ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", V.Mesh.TriCount);
                        ImGui::TextDisabled("GPU textures"); ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", V.Mesh.TexCount);
                    }
                }
                else if (Sel.Kind == 1) // image
                {
                    ImGui::TextDisabled("Dimensions"); ImGui::SameLine(Em * 7.0f); ImGui::Text("%d x %d", Sel.ImgW, Sel.ImgH);
                    ImGui::TextDisabled("Decoded");    ImGui::SameLine(Em * 7.0f); ImGui::TextUnformatted(V.ImageSRV ? "yes" : "no");
                }
                else if (Sel.Kind == 2) // audio
                {
                    if (V.Audio.IsLoaded())
                    {
                        ImGui::TextDisabled("Sample rate"); ImGui::SameLine(Em * 7.0f); ImGui::Text("%u Hz", V.Audio.SampleRate());
                        ImGui::TextDisabled("Channels");    ImGui::SameLine(Em * 7.0f); ImGui::Text("%d", V.Audio.Channels());
                        ImGui::TextDisabled("Duration");    ImGui::SameLine(Em * 7.0f); ImGui::Text("%.2fs", V.Audio.Duration());
                    }
                    else ImGui::TextDisabled("(could not decode)");
                }
                else if (Sel.Kind == 3) // anim
                {
                    ImGui::TextDisabled("Frames");     ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Frames);
                    ImGui::TextDisabled("Frame rate"); ImGui::SameLine(Em * 7.0f); ImGui::Text("%.2f fps", Sel.FrameRate);
                    ImGui::TextDisabled("Duration");   ImGui::SameLine(Em * 7.0f); ImGui::Text("%.2fs", Sel.FrameRate > 0.0f ? (float)Sel.Frames / Sel.FrameRate : 0.0f);
                    ImGui::TextDisabled("Bones");       ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Bones);
                    ImGui::TextDisabled("Looping");     ImGui::SameLine(Em * 7.0f); ImGui::TextUnformatted(Sel.Looping ? "yes" : "no");
                }
                else if (Sel.Kind == 4) // map
                {
                    ImGui::TextDisabled("Meshes");  ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Meshes);
                    ImGui::TextDisabled("Verts");   ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Verts);
                    ImGui::TextDisabled("Tris");    ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", Sel.Tris);
                    if (V.Mesh.Valid)
                    {
                        ImGui::TextDisabled("GPU textures"); ImGui::SameLine(Em * 7.0f); ImGui::Text("%u", V.Mesh.TexCount);
                    }
                }
            }
        }

        // The rig an anim plays on read as one skeleton (LoadRigGeometry) and uploaded on its own thread:
        // the rig shown plays on until it is in (PollAnimRig), then its playback starts over.
        void LoadAnimRig(ShellState& S, const std::vector<std::string>& Paths, const std::string& Label, float Score, bool Manual)
        {
            ViewportState& V = S.Viewport;
            V.AnimRigPaths = Paths; V.AnimRigLabel = Label; V.AnimRigScore = Score; V.AnimRigManual = Manual;
            V.AnimModelPick = -1;
            for (int k = 0; k < (int)S.Catalog.Models.size(); k++) if (S.Catalog.Models[k].Path == Paths.front()) { V.AnimModelPick = k; break; }
            auto L = std::make_shared<AnimRigLoad>();
            L->Paths = Paths;
            V.AnimRigLoading = L;
            ComPtr<ID3D11Device> D = S.Dev;
            std::thread([L, D, Label] {
                AppLog::Timer Bind("anim preview model " + Label, spdlog::level::info, 300);
                L->Ok = LoadRigGeometry(L->Paths, L->Bind);
                if (L->Ok) L->Mesh = BuildGpuMesh(D.Get(), L->Bind);
                std::vector<char> Used(L->Bind.Bones.size(), 0);
                for (size_t k = 0; k < L->Bind.VtxBoneIdx.size() && k < L->Bind.VtxBoneWeight.size(); k++)
                    if (L->Bind.VtxBoneIdx[k] >= 0 && (size_t)L->Bind.VtxBoneIdx[k] < Used.size() && L->Bind.VtxBoneWeight[k] > 0) Used[L->Bind.VtxBoneIdx[k]] = 1;
                double Sum[3] = {};
                for (size_t b = 0; b < Used.size(); b++)
                    if (Used[b])
                    {
                        L->SkinBones.push_back((int)b);
                        for (int c = 0; c < 3; c++) Sum[c] += L->Bind.Bones[b].Pos[c];
                    }
                for (int c = 0; c < 3; c++) L->Center[c] = L->SkinBones.empty() ? 0.0f : (float)(Sum[c] / L->SkinBones.size());
                L->Done = true;
            }).detach();
        }

        // The rig LoadAnimRig asked for, shown once read (a load the selection moved past is dropped)
        void PollAnimRig(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            const std::shared_ptr<AnimRigLoad> L = V.AnimRigLoading;
            if (!L || !L->Done) return;
            V.AnimRigLoading.reset();
            if (L->Paths != V.AnimRigPaths) return;
            V.AnimBindOk = L->Ok;
            V.AnimBind = std::move(L->Bind);
            V.Loader.Forget();
            V.Mesh = V.AnimBindOk ? std::move(L->Mesh) : GpuMesh{};
            ResetCamera(V);
            V.AnimSkinBones = std::move(L->SkinBones);
            for (int c = 0; c < 3; c++) V.AnimBindCenter[c] = L->Center[c];
            V.AnimFramed = false;
            V.AnimFrame = 0.0f; V.AnimPlaying = V.AnimBindOk;
        }

        // anim: the model it plays on (picked for it, or from the list by score), then play/pause/scrub
        void DrawAnimControls(ShellState& S)
        {
            auto& Models = S.Catalog.Models;
            ViewportState& V = S.Viewport;
            const Item& A = Models[S.Selected];
            // the clip's own numbers (a folder still being read has the item's at 0)
            const uint32_t Frames = V.AnimClipOk ? V.AnimClip.FrameCount : A.Frames;
            const float Rate = V.AnimClipOk ? V.AnimClip.FrameRate : A.FrameRate;
            const bool Looping = V.AnimClipOk ? V.AnimClip.Looping : A.Looping;
            Theme::PushSmall();
            ImGui::TextDisabled("%u frames  \xC2\xB7  %.1f fps  \xC2\xB7  %.2fs  \xC2\xB7  %u bones  \xC2\xB7  %s",
                Frames, Rate, Rate > 0.0f ? (float)Frames / Rate : 0.0f, V.AnimClipOk ? (uint32_t)V.AnimClip.Bones.size() : A.Bones,
                Looping ? "looping" : "one-shot");
            Theme::PopFont();
            if (!V.AnimClipOk) ImGui::TextDisabled("Could not read this animation");
            else
            {
                // the pick, followed while it changes (a game's reference models coming in)
                AnimRigs::Pick Pick;
                const bool Known = S.Rigs->PickFor(A.Path, Pick);
                if (Known && !Pick.Paths.empty() && Pick.Paths != V.AnimRigPaths) LoadAnimRig(S, Pick.Paths, Pick.Label, Pick.Score, Pick.Manual);
                PollAnimRig(S);
                if (!Known) ImGui::TextDisabled("Finding a model to play it on\xE2\x80\xA6");
                else if (V.AnimRigLoading) ImGui::TextDisabled("Loading %s\xE2\x80\xA6", V.AnimRigLabel.c_str());
                else if (Pick.Paths.empty()) ImGui::TextDisabled("No model in the Library has its bones: add the folder of its model");
                else ImGui::Text("Plays on %s  \xC2\xB7  %.0f%% of its bones%s%s", V.AnimRigLabel.c_str(), V.AnimRigScore * 100.0f,
                                 V.AnimRigManual ? "  \xC2\xB7  your choice" : "", Pick.Reference ? "  \xC2\xB7  the game's reference model" : "");
                if (Known)
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Change\xE2\x80\xA6") && !V.ShowDetails)
                    {
                        V.ShowDetails = true;
                        SettingsManager::SetSetting("viewport_details", "true");
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose the model it plays on, in the details sidebar");
                }
                // the bones it moves that no model has: the model it was made for is not here
                if (Known && !Pick.Paths.empty() && !V.AnimRigLoading && Pick.OwnModelAbsent)
                    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "Its own model is not in the Library: %.0f%% of its bones are in no model",
                                       Pick.Unmodelled * 100.0f);

                const bool Loaded = !V.AnimRigPaths.empty() && !V.AnimRigLoading;
                if (Loaded && !V.AnimBindOk) ImGui::TextDisabled("That model could not be read, or has no mesh to show");
                else if (Loaded && V.AnimBind.Bones.empty()) ImGui::TextDisabled("That model has no skeleton: nothing to animate");
                else if (Loaded && V.AnimBind.VtxBoneIdx.empty()) ImGui::TextDisabled("That model has no skin weights: it shows but won't move");

                if (Loaded && V.AnimBindOk && Frames > 0)
                {
                    if (Theme::IconButton("play", V.AnimPlaying ? Theme::Icon::Pause : Theme::Icon::Play, V.AnimPlaying ? "Pause" : "Play"))
                        V.AnimPlaying = !V.AnimPlaying;
                    ImGui::SameLine();
                    const float MaxFrame = std::max(0.0f, (float)Frames - 1.0f);
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##animframe", &V.AnimFrame, 0.0f, MaxFrame, "Frame %.1f")) V.AnimPlaying = false;

                    if (V.AnimPlaying && Rate > 0.0f)
                    {
                        V.AnimFrame += ImGui::GetIO().DeltaTime * Rate;
                        if (V.AnimFrame > MaxFrame)
                        {
                            if (Looping) V.AnimFrame = std::fmod(V.AnimFrame, MaxFrame + 1.0f);
                            else { V.AnimFrame = MaxFrame; V.AnimPlaying = false; }
                        }
                    }

                    // Re-evaluated every frame (not just while Playing) so scrubbing the slider above
                    // updates the mesh too.
                    std::vector<SkeletonPoseBone> Pose;
                    EvaluateSkeletonPose(V.AnimBind, V.AnimClip, V.AnimFrame, Pose);
                    std::vector<float> SkPos, SkNrm;
                    SkinPreviewGeometry(V.AnimBind, Pose, SkPos, SkNrm);
                    // the skinned bones' centroid kept where the bind pose has it across the ground, at
                    // the first pose's height (a crawl lies low, a jump still rises), as the grid's cells do
                    if (!V.AnimSkinBones.empty() && Pose.size() == V.AnimBind.Bones.size())
                    {
                        double Sum[3] = {};
                        for (const int b : V.AnimSkinBones) for (int c = 0; c < 3; c++) Sum[c] += Pose[b].Pos[c];
                        float Now3[3];
                        for (int c = 0; c < 3; c++) Now3[c] = (float)(Sum[c] / V.AnimSkinBones.size());
                        if (!V.AnimFramed) { V.AnimFirstZ = Now3[2]; V.AnimFramed = true; }
                        const float Shift[3] = { V.AnimBindCenter[0] - Now3[0], V.AnimBindCenter[1] - Now3[1], V.AnimBindCenter[2] - V.AnimFirstZ };
                        for (size_t v = 0; v + 2 < SkPos.size(); v += 3) for (int c = 0; c < 3; c++) SkPos[v + c] += Shift[c];
                    }
                    UpdateGpuMeshVertices(S.Dev.Get(), V.Mesh, SkPos, SkNrm, V.AnimBind.UV);
                }
            }
            ImGui::Spacing();
        }

        // anim, in the sidebar: the models it can play on, best fit first, filtered by name
        void DrawAnimRigPicker(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            const Item& A = S.Catalog.Models[S.Selected];
            if (!V.AnimClipOk) return;
            ImGui::SeparatorText("Plays on");
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##animmodelfilter", "Filter by name\xE2\x80\xA6", V.AnimModelFilter, sizeof(V.AnimModelFilter));
            std::vector<AnimRigs::Candidate> Ranked;
            S.Rigs->Ranked(A.Path, Ranked);
            if (ImGui::BeginListBox("##animmodels", ImVec2(-1, ImGui::GetTextLineHeightWithSpacing() * 9.0f)))
            {
                if (ImGui::Selectable("Automatic (best fit)", !V.AnimRigManual) && V.AnimRigManual)
                {
                    S.Rigs->SetManual(A.Path, std::string());
                    V.AnimRigPaths.clear();
                }
                for (int k = 0; k < (int)Ranked.size(); k++)
                {
                    const AnimRigs::Candidate& C = Ranked[k];
                    if (V.AnimModelFilter[0] && !NameMatches(V.AnimModelFilter, C.Name)) continue;
                    const bool IsPicked = V.AnimRigManual && V.AnimRigPaths.size() == 1 && V.AnimRigPaths[0] == C.Path;
                    char Line[512];
                    snprintf(Line, sizeof(Line), "%3.0f%%  %s%s", C.Score * 100.0f, C.Name.c_str(), C.Reference ? "  (reference)" : "");
                    ImGui::PushID(k);
                    if (ImGui::Selectable(Line, IsPicked) && !IsPicked)
                    {
                        // the anim's grid cell plays on it too
                        S.Rigs->SetManual(A.Path, C.Path);
                        LoadAnimRig(S, { C.Path }, C.Name, C.Score, true);
                    }
                    ImGui::PopID();
                }
                ImGui::EndListBox();
            }
        }

        // 3D model, map, or an animated model - same GPU mesh, same orbit viewport
        // The camo row of a weapon previewed from Load Game: its camo, the list to choose another from (read
        // the first time it is opened), and a moving one's pause
        void DrawCamoBar(ShellState& S)
        {
            ViewportState& V = S.Viewport;
            PreviewCamos& C = S.Camos;
            const auto Label = [](const DiskGame::IDiskZone::CamoChoice& K) { return K.Display.empty() ? K.Name : K.Display; };
            std::string Worn = C.Worn.empty() ? "None" : C.Worn;
            for (const auto& K : C.List)
                if (K.Name == C.Worn) Worn = Label(K);
            const bool Open = ImGui::Button((C.Busy ? "Camo: reading\xE2\x80\xA6###camo" : "Camo: " + Worn + "###camo").c_str()) || V.CamoOpen;
            const ImVec2 Under(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4.0f);
            if (ImGui::IsItemHovered() && !C.Listed) ImGui::SetTooltip("Choose the camo it wears");
            V.CamoOpen = false;
            if (Open)
            {
                ImGui::OpenPopup("##camos");
                if (!C.Listed) C.WantList = true;
            }
            if (V.Mesh.CamoMoves)
            {
                ImGui::SameLine();
                if (Theme::IconButton("camoplay", V.CamoPlaying ? Theme::Icon::Pause : Theme::Icon::Play, V.CamoPlaying ? "Pause the camo" : "Play the camo"))
                    V.CamoPlaying = !V.CamoPlaying;
            }
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
            ImGui::SetNextWindowPos(Under, ImGuiCond_Appearing);
            if (ImGui::BeginPopup("##camos"))
            {
                const float Em = ImGui::GetFontSize();
                if (!C.Listed) ImGui::TextDisabled("Reading the camos\xE2\x80\xA6");
                else if (C.List.empty()) ImGui::TextDisabled("No camo of the game covers this model's materials");
                else
                {
                    ImGui::SetNextItemWidth(Em * 14.0f);
                    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                    ImGui::InputTextWithHint("##camofilter", "Search\xE2\x80\xA6", V.CamoFilter, sizeof(V.CamoFilter));
                    ImGui::SameLine();
                    if (Theme::Pill("Animated", V.CamoMovingOnly)) V.CamoMovingOnly = !V.CamoMovingOnly;
                    // the rows: -1 the weapon without one, when nothing is searched
                    std::vector<int> Shown;
                    if (V.CamoFilter[0] == 0) Shown.push_back(-1);
                    for (int K = 0; K < (int)C.List.size(); K++)
                        if ((!V.CamoMovingOnly || C.List[K].Moves) && (V.CamoFilter[0] == 0 || ContainsNoCase(Label(C.List[K]), V.CamoFilter) || ContainsNoCase(C.List[K].Name, V.CamoFilter)))
                            Shown.push_back(K);
                    if (ImGui::BeginChild("##camolist", ImVec2(Em * 22.0f, Em * 22.0f)))
                    {
                        int Picked = -2;
                        PickList::Rows({ PickList::Selection, (int)Shown.size(), [&](int I, bool On) { if (On) Picked = Shown[I]; }, [](bool) {} },
                                       [&](ImGuiListClipper& Clip) {
                            while (Clip.Step())
                                for (int I = Clip.DisplayStart; I < Clip.DisplayEnd; I++)
                                {
                                    const int K = Shown[I];
                                    const std::string Name = K < 0 ? std::string() : C.List[K].Name;
                                    ImGui::PushID(K);
                                    PickList::Item(I);
                                    ImGui::Selectable(K < 0 ? "None" : Label(C.List[K]).c_str(), Name == C.Worn, ImGuiSelectableFlags_NoAutoClosePopups);
                                    if (K >= 0 && C.List[K].Moves)
                                    {
                                        ImGui::SameLine();
                                        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - Em * 1.4f));
                                        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Muted);
                                        ImGui::TextUnformatted(Theme::Icon::Play);
                                        ImGui::PopStyleColor();
                                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Animated");
                                    }
                                    ImGui::PopID();
                                }
                        });
                        if (Picked >= -1 && !C.Busy)
                            if (const std::string Name = Picked < 0 ? std::string() : C.List[Picked].Name; Name != C.Worn)
                                C.Wear = Name, C.WantWear = true, V.KeepCamera = true;
                    }
                    ImGui::EndChild();
                }
                ImGui::EndPopup();
            }
            ImGui::PopStyleVar();
        }
        // the model shown is the one Load Game previewed, with camos to choose from
        bool ShowsPreviewed(const ShellState& S)
        {
            if (S.Camos.Model.empty() || S.Selected < 0) return false;
            const Item& I = S.Catalog.Models[S.Selected];
            return I.Kind == 0 && IsPreview(I.Path) && ContainsNoCase(I.Path, ("\\" + ExportNaming::SafeFileName(S.Camos.Model) + "\\").c_str());
        }

        void Draw3DView(ShellState& S, int SelKind)
        {
            const auto& Models = S.Catalog.Models;
            ViewportState& V = S.Viewport;
            ImGuiIO& io = ImGui::GetIO();
            ImVec2 Avail = ImGui::GetContentRegionAvail();
            const int VW = (int)std::max(16.0f, Avail.x), VH = (int)std::max(16.0f, Avail.y);
            V.ViewAspect = (float)VW / (float)VH;
            {
                auto& F = V.Fitted;
                const bool Moved = V.Yaw != F.Yaw || V.Pitch != F.Pitch || V.DistScale != F.DistScale || V.Pan.x != F.Pan.x || V.Pan.y != F.Pan.y || V.Pan.z != F.Pan.z;
                if (F.Kept && Moved) F.Kept = false;
                else if (F.Kept && std::abs(V.ViewAspect - F.Aspect) > F.Aspect * 0.01f) FitCamera(V);
            }
            RenderMeshToRT(V, S.Dev.Get(), S.Ctx.Get(), VW, VH);
            if (V.Vrt.OutputSRV)
            {
                ImGui::Image((ImTextureID)(intptr_t)V.Vrt.OutputSRV.Get(), ImVec2((float)VW, (float)VH));
                const ImVec2 ViewMin = ImGui::GetItemRectMin(), ViewMax = ImGui::GetItemRectMax();
                const bool ViewHovered = ImGui::IsItemHovered();
                if (V.Loader.Busy()) DrawLoadingOverlay(ViewMin, ViewMax);
                // the toolbar over the view's top left corner, on a dark plate (its own child window: the
                // view under it takes no drag while the pointer is on it)
                {
                    const ImVec2 Back = ImGui::GetCursorScreenPos();
                    const float Pad = ImGui::GetStyle().ItemSpacing.x;
                    ImGui::SetCursorScreenPos(ImVec2(ViewMin.x + Pad, ViewMin.y + Pad));
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(Theme::Base.x, Theme::Base.y, Theme::Base.z, 0.78f));
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
                    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, 4));
                    if (ImGui::BeginChild("##viewtools", ImVec2(0, 0), ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                                          ImGuiWindowFlags_NoScrollbar))
                    {
                        DrawScreenshotBar(V, SelKind == 3 && !V.AnimRigPaths.empty() ? V.AnimRigLabel.substr(0, V.AnimRigLabel.find(' ')) + "_" + Models[S.Selected].Name : Models[S.Selected].Name,
                                          ViewMax.x - Pad - 4.0f);
                        if (ShowsPreviewed(S)) DrawCamoBar(S);
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleVar(2);
                    ImGui::PopStyleColor();
                    ImGui::SetCursorScreenPos(Back);
                    ImGui::Dummy(ImVec2(0, 0));   // the cursor moved back: an item there, as ImGui asks
                }
                if (ViewHovered)
                {
                    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                    {
                        ImVec2 D = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
                        V.Yaw -= D.x * 0.01f; V.Pitch += D.y * 0.01f;   // the model follows the mouse
                        V.Pitch = std::max(-1.5f, std::min(1.5f, V.Pitch));
                        ImGui::ResetMouseDragDelta(ImGuiMouseButton_Left);
                    }
                    if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))
                    {
                        ImVec2 D = ImGui::GetMouseDragDelta(ImGuiMouseButton_Middle, 0.0f);
                        PanPreviewCamera(OrbitPreviewCamera(V.Mesh, V.Yaw, V.Pitch, V.DistScale, V.Pan), D.x, D.y, (float)VH, V.Pan);
                        ImGui::ResetMouseDragDelta(ImGuiMouseButton_Middle);
                    }
                    if (io.MouseWheel != 0.0f)
                    {
                        V.DistScale *= (io.MouseWheel > 0) ? 0.88f : 1.136f;
                        V.DistScale = std::max(0.02f, std::min(8.0f, V.DistScale));
                    }
                }
            }
        }
    }

    ViewportState::ViewportState(ID3D11Device* Dev, ID3D11DeviceContext* Ctx)
        : Renderer(Dev), FxPanel(Dev, Ctx)
    {
        ShotScale = std::clamp(std::atoi(SettingsManager::GetSetting("preview_shot_scale", "1").c_str()), 1, 4);
        Lighting.Exposure = SettingsManager::GetSettingFloat("preview_exposure", 0.0f, -4.0f, 4.0f);
        Lighting.Lights = SettingsManager::GetSettingFloat("preview_lights", Lighting.Lights, 0.0f, 3.0f);
        Lighting.Specular = SettingsManager::GetSetting("preview_specular", "true") != "false";
        LoadPreviewEnvironmentSettings(Lighting);
        Lighting.Shadow = LoadPreviewShadowSettings();
        ShowDetails = SettingsManager::GetSetting("viewport_details", "false") == "true";
    }

    void ResetCamera(ViewportState& V)
    {
        V.Yaw = 0.9f; V.Pitch = 0.32f; V.DistScale = 1.0f; V.Pan = {};
        FitCamera(V);
    }

    void ShowMesh(ViewportState& V)
    {
        if (!std::exchange(V.KeepCamera, false)) ResetCamera(V);
    }

    void SyncAnimRigs(ShellState& S, bool Walking)
    {
        if (Walking || S.RigModelsVersion == S.Catalog.ModelsVersion + 1) return;
        S.RigModelsVersion = S.Catalog.ModelsVersion + 1;
        std::vector<AnimRigs::ModelRef> Listed;
        for (const Item& M : S.Catalog.Models)
            if (M.Kind == 0) Listed.push_back({ M.Path, M.Name });
        S.Rigs->SetModels(std::move(Listed), S.RigModelsVersion);
    }

    void LoadSelection(ShellState& S, int i)
    {
        const auto& Models = S.Catalog.Models;
        ViewportState& V = S.Viewport;
        static const char* KindNames[] = { "model", "image", "audio", "anim", "map", "fx", "video" };
        AppLog::Timer Preview(std::string("preview ") + KindNames[Models[i].Kind % 7] + " " + Models[i].Path, spdlog::level::info, 300);
        S.Selected = i;
        V.ImageSRV.Reset(); V.ImageW = V.ImageH = 0;
        UnloadVideo(V);   // before the sound it plays
        V.Audio.Unload(); // stop / release any audio from the previous selection
        V.AnimClipOk = false; V.AnimModelPick = -1; V.AnimBindOk = false; V.AnimPlaying = false; V.AnimFrame = 0.0f;
        V.AnimRigPaths.clear(); V.AnimRigLabel.clear(); V.AnimRigScore = 0; V.AnimRigManual = false;
        const Item& Sel = Models[i];
        if (Sel.Kind != 0 && Sel.Kind != 4) { V.Loader.Forget(); V.Mesh = GpuMesh{}; }
        if (Sel.Kind == 5) V.FxPanel.Load(Sel.Path); else V.FxPanel.Unload();

        if (Sel.Kind == 3) // anim: no mesh of its own - the model it plays on is picked for it (DrawAnimControls)
        {
            AppLog::Timer Read("read anim");
            V.AnimClipOk = ReadAnimClip(Sel.Path, V.AnimClip);
        }
        else if (Sel.Kind == 0) // model: the whole character, or the parts sharing the base name
        {
            V.BodyAlone = false;
            ShowModel(S);
            Preview.Detail("(queued)");
        }
        else if (Sel.Kind == 1) // image
        {
            V.ImageSRV = LoadImageSRV(S.Dev.Get(), Sel.Path, Sel.Format, V.ImageW, V.ImageH);
        }
        else if (Sel.Kind == 6) LoadVideo(S, Sel);
        else if (Sel.Kind == 2) // audio: decode straight to PCM for playback + waveform
        {
            AppLog::Timer Decode("audio decode");
            V.Audio.Load(Sel.Path, Sel.Format);
        }
        else if (Sel.Kind == 4) // map: one standalone .glb scene, no multi-part assembly
        {
            ComPtr<ID3D11Device> D = S.Dev;
            const std::string Path = Sel.Path;
            RequestMesh(V, "map|" + Path, [D, Path](const std::function<bool()>& Cancelled) {
                PreviewGeometry Geo;
                GlbPreviewOptions Options;
                Options.Cancelled = Cancelled;
                GlbPreviewStats St;
                const bool Ok = LoadPreviewGeometryGlb(Path, Geo, Options, &St);
                AppLog::Log().info("map preview {}: read {:.0f} ms, parse {:.0f} ms, geometry {:.0f} ms, textures {:.0f} ms ({} of {} read, {} missing), "
                                   "{} of {} triangles", Path, St.ReadMs, St.ParseMs, St.GeometryMs, St.TexturesMs, St.ImagesRead, St.Images,
                                   St.ImagesMissing, St.TrianglesKept, St.Triangles);
                if (!Ok) return GpuMesh{};
                GpuMesh Mesh = BuildGpuMesh(D.Get(), Geo);
                FramePreviewForTurn(Geo, 0.32f, Mesh, true);   // the play area (ResetCamera's pitch), not the vistas around it
                return Mesh;
            });
        }
    }

    // Merges a user-picked set of model parts into one scene (e.g. a weapon body plus its Ctrl+clicked
    // attachments), seated by LoadPreviewGeometry. The first path is the reference frame every other
    // part aligns onto, so the part with the most bones goes first.
    void LoadMerged(ShellState& S, const std::set<int>& Picks)
    {
        const auto& Models = S.Catalog.Models;
        ViewportState& V = S.Viewport;
        std::vector<int> Idxs(Picks.begin(), Picks.end());
        std::vector<int> ModelIdxs;
        for (int i : Idxs) if (i >= 0 && i < (int)Models.size() && Models[i].Kind == 0) ModelIdxs.push_back(i);
        if (ModelIdxs.empty()) return;
        std::sort(ModelIdxs.begin(), ModelIdxs.end(), [&](int a, int b) { return Models[a].Bones > Models[b].Bones; });

        S.Selected = ModelIdxs.front();
        V.ImageSRV.Reset(); V.ImageW = V.ImageH = 0; V.Audio.Unload();
        V.WholePath.clear(), V.ModelNote.clear(), V.BodyAlone = false;
        V.ShownPath = Models[S.Selected].Path;
        // a model picked twice (its preview and its export, its Cast and its SEModel) is drawn once
        std::vector<ModelWhole::File> Files;
        for (int i : ModelIdxs) Files.push_back({ Models[i].Path, Models[i].Name, Models[i].Root, i });
        std::vector<std::string> Paths;
        for (const auto& F : ModelWhole::OnePerModel(Files, Files.front())) Paths.push_back(F.Path);
        RequestModels(S, Paths);
    }

    // Nothing selected: where an asset to show comes from, centred in the view
    static void DrawEmptyView()
    {
        const ImVec2 Avail = ImGui::GetContentRegionAvail();
        const float X0 = ImGui::GetCursorPosX();
        const auto Centred = [&](const char* Text) {
            ImGui::SetCursorPosX(X0 + std::max(0.0f, (Avail.x - ImGui::CalcTextSize(Text).x) * 0.5f));
            ImGui::TextUnformatted(Text);
        };
        const char* Steps[] = {
            "Extract: pick a game, search its assets, double-click one to preview it",
            "Library: open a folder of exports, then click an asset",
        };
        const float Line = ImGui::GetTextLineHeightWithSpacing();
        const float Glyph = ImGui::GetFontSize() * 3.0f;
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, (Avail.y - Glyph - Line * 4.0f) * 0.42f));
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Muted);
        ImGui::PushFont(nullptr, Glyph);
        Centred(Theme::Icon::Model);
        ImGui::PopFont();
        ImGui::PopStyleColor();
        ImGui::Spacing();
        Theme::PushTitle();
        Centred("Nothing selected");
        Theme::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Muted);
        for (const char* Step : Steps) Centred(Step);
        ImGui::PopStyleColor();
    }

    void DrawViewportPanel(ShellState& S)
    {
        ViewportState& V = S.Viewport;
        ImGui::Begin("Viewport");

        const int SelKind = (S.Selected >= 0 && S.Selected < (int)S.Catalog.Models.size()) ? S.Catalog.Models[S.Selected].Kind : -1;
        if (SelKind >= 0) DrawSelectionHeader(S);
        // the sidebar's width, taken from the view's
        const float SideW = SelKind >= 0 && V.ShowDetails ? std::min(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x * 0.45f) : 0.0f;
        if (SideW > 0) ImGui::BeginChild("##view", ImVec2(ImGui::GetContentRegionAvail().x - SideW - ImGui::GetStyle().ItemSpacing.x, 0));
        if (SelKind == 3) DrawAnimControls(S);

        if (SelKind == 0 || SelKind == 4 || (SelKind == 3 && V.AnimBindOk)) Draw3DView(S, SelKind);
        else if (SelKind == 1) // image
        {
            if (V.ImageSRV)
            {
                if (V.LastZoomedImage != V.ImageSRV.Get()) { V.ImageZoom = 1.0f; V.LastZoomedImage = V.ImageSRV.Get(); }
                DrawZoomableImage(V.ImageSRV.Get(), V.ImageW, V.ImageH, V.ImageZoom);
            }
            else ImGui::TextDisabled("Could not decode this image");
        }
        else if (SelKind == 2) // audio
        {
            DrawAudioPlayer(V.Audio, S.Catalog.Models[S.Selected].Format);
        }
        else if (SelKind == 5) V.FxPanel.Draw(); // an effect: FxPreviewPanel
        else if (SelKind == 6) DrawVideoView(S);
        else if (SelKind == 3) {} // anim with no model picked yet (or it failed to load) - the picker
                                   // UI above already covers this; nothing more to show here.
        else DrawEmptyView();
        if (SideW > 0)
        {
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Raised);
            if (ImGui::BeginChild("##details", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding))
            {
                if (SelKind == 3) DrawAnimRigPicker(S);
                DrawDetails(S);
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        ImGui::End();
    }
}
