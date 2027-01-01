#include "stdafx.h"

#include "Bo3Skeleton.h"

#include "WraithModel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <format>
#include <map>

namespace
{
    constexpr const char* CommentHead = "Bone turned to Black Ops III's axes: ";

    // half a turn about one axis, or none
    enum class Half { None, X, Y, Z };

    const std::map<std::string, Half>& Turns()
    {
        static const std::map<std::string, Half> All = [] {
            std::map<std::string, Half> T;
            for (const char* B : { "j_mainroot", "j_spinelower", "j_spineupper", "j_spine4", "j_neck", "j_head", "j_helmet" }) T[B] = Half::X;
            for (const char* B : { "j_hip", "j_hiptwist", "j_knee" })
            {
                T[std::string(B) + "_le"] = Half::X;
                T[std::string(B) + "_ri"] = Half::Y;
            }
            for (const char* B : { "j_ankle", "j_ball", "j_clavicle", "j_shoulder", "j_shouldertwist", "j_elbow", "j_wrist", "j_wristtwist" })
            {
                T[std::string(B) + "_le"] = Half::None;
                T[std::string(B) + "_ri"] = Half::Z;
            }
            return T;
        }();
        return All;
    }

    std::string Lower(std::string S)
    {
        std::transform(S.begin(), S.end(), S.begin(), [](unsigned char C) { return (char)std::tolower(C); });
        return S;
    }

    // Whether the rig is on the other axes: the right knee along its thigh's X. No right leg (a head): yes
    bool OtherAxes(const WraithModel& Model, const std::map<std::string, size_t>& Index)
    {
        const auto Hip = Index.find("j_hip_ri"), Knee = Index.find("j_knee_ri");
        if (Hip == Index.end() || Knee == Index.end()) return true;
        const auto& H = Model.Bones[Hip->second];
        const Vector3 V = Model.Bones[Knee->second].GlobalPosition - H.GlobalPosition;
        const Vector3 X = Matrix::TransformVector(V, Matrix::CreateFromQuaternion(~H.GlobalRotation));
        return X.X > 0;
    }
}

namespace Bo3Skeleton
{
    std::vector<Turn> Apply(WraithModel& Model)
    {
        std::vector<Turn> Out;
        auto& Bones = Model.Bones;
        std::map<std::string, size_t> Index;
        for (size_t I = 0; I < Bones.size(); I++)
        {
            if (Bones[I].BoneParent >= (int32_t)I) return Out;   // a parent after its child
            Index.emplace(Lower(Bones[I].TagName), I);
        }
        if (!Index.count("j_head") && !Index.count("j_mainroot")) return Out;
        if (!OtherAxes(Model, Index)) return Out;

        // the bones above one Black Ops III has
        std::vector<bool> Above(Bones.size(), false);
        for (size_t I = Bones.size(); I-- > 0;)
        {
            const int32_t P = Bones[I].BoneParent;
            if (P >= 0 && (Above[I] || Turns().count(Lower(Bones[I].TagName)))) Above[P] = true;
        }
        std::vector<Quaternion> Was;
        for (const auto& B : Bones) Was.push_back(B.GlobalRotation);
        for (size_t I = 0; I < Bones.size(); I++)
        {
            auto& B = Bones[I];
            Quaternion T = Quaternion::Identity();
            if (const auto It = Turns().find(Lower(B.TagName)); It != Turns().end())
            {
                if (It->second == Half::None) continue;
                T = Quaternion(It->second == Half::X ? 1.f : 0.f, It->second == Half::Y ? 1.f : 0.f, It->second == Half::Z ? 1.f : 0.f, 0.f);
            }
            else if (Above[I] && B.BoneParent >= 0 && Lower(B.TagName).rfind("tag_", 0) != 0)
            {
                // as its parent, itself turned already
                T = ~Was[I] * Bones[B.BoneParent].GlobalRotation;
                T.Normalize();
            }
            else
                continue;
            B.GlobalRotation = Was[I] * T;
            Turn R;
            R.Bone = B.TagName;
            R.Rotation[0] = T.X, R.Rotation[1] = T.Y, R.Rotation[2] = T.Z, R.Rotation[3] = T.W;
            Out.push_back(std::move(R));
        }
        Model.GenerateLocalPositions(true, true);
        return Out;
    }

    std::string Comment(const Turn& T)
    {
        return std::format("{}{} {:.9g} {:.9g} {:.9g} {:.9g}", CommentHead, T.Bone, T.Rotation[0], T.Rotation[1], T.Rotation[2], T.Rotation[3]);
    }

    bool FromComment(const std::string& Line, Turn& Out)
    {
        const std::string Head = CommentHead;
        const size_t At = Line.find(Head);
        if (At == std::string::npos) return false;
        char Name[128] = {};
        double Q[4] = {};
        if (sscanf_s(Line.c_str() + At + Head.size(), "%127s %lf %lf %lf %lf", Name, (unsigned)sizeof(Name), &Q[0], &Q[1], &Q[2], &Q[3]) != 5) return false;
        if (std::abs(Q[0] * Q[0] + Q[1] * Q[1] + Q[2] * Q[2] + Q[3] * Q[3] - 1) > 1e-3) return false;
        Out.Bone = Name;
        for (int I = 0; I < 4; I++) Out.Rotation[I] = Q[I];
        return true;
    }

    std::string SelfTest()
    {
        std::string Out;
        const auto Check = [&](bool Ok, const char* What) { if (!Ok) Out += std::format("Bo3Skeleton: {}\n", What); };
        // a hip, a bone Black Ops III has not above it, its knee along Side of its X
        const auto Rig = [](float Side) {
            WraithModel M;
            const auto Add = [&](const char* Name, int Parent, float Z) {
                auto& B = M.AddBone();
                B.TagName = Name, B.BoneParent = Parent;
                B.GlobalRotation = Quaternion(0, 0.70710678f, 0, 0.70710678f);   // X down
                B.GlobalPosition = Vector3(0, 0, Z);
            };
            Add("j_mainroot", -1, 40), Add("pelvis", 0, 39), Add("j_hip_ri", 1, 38), Add("j_knee_ri", 2, 38 - 18 * Side);
            M.GenerateLocalPositions(true, true);
            return M;
        };
        WraithModel Iw = Rig(1), Bo3 = Rig(-1);
        const auto Turns = Apply(Iw);
        Check(Turns.size() == 4 && Apply(Bo3).empty() && Apply(Iw).empty(), "the other axes told from Black Ops III's");
        const auto& Knee = Iw.Bones[3];
        Check(std::abs(Knee.LocalPosition.X + 18) < 1e-3 && std::abs(Knee.GlobalPosition.Z - 20) < 1e-3, "the right knee on the other side of its thigh's X, where it was");
        Check(std::abs(std::abs(Iw.Bones[1].LocalRotation.W) - 1) < 1e-4, "a bone Black Ops III has not lies as its parent");
        Turn Read;
        Check(Turns.size() == 4 && FromComment(Comment(Turns[2]), Read) && Read.Bone == "j_hip_ri" && std::abs(Read.Rotation[1] - 1) < 1e-6 && !FromComment("Bone", Read),
              "a turn read back from its comment");
        return Out;
    }
}
