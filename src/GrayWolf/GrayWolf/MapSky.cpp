#include "stdafx.h"

#include "MapSky.h"

#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "MapLive.h"
#include "MapScene.h"
#include "Strings.h"

#include "DirectXTex.h"
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <vector>

namespace Maps
{
    namespace
    {
        constexpr float Pi = 3.14159265358979f;

        std::mutex ResultLock;
        std::map<std::string, SkyPanorama>& Results()
        {
            static std::map<std::string, SkyPanorama> All;
            return All;
        }

        // An image (a cube's face) as linear RGB floats (RGBA: four a texel)
        struct Face
        {
            uint32_t W = 0, H = 0;
            std::vector<float> Rgba;
            void Sample(float S, float T, float* Out) const
            {
                // bilinear, clamped to the face (the seam between faces is one texel)
                const float X = std::clamp(S * W - 0.5f, 0.0f, (float)W - 1), Y = std::clamp(T * H - 0.5f, 0.0f, (float)H - 1);
                const uint32_t X0 = (uint32_t)X, Y0 = (uint32_t)Y;
                const uint32_t X1 = (std::min)(X0 + 1, W - 1), Y1 = (std::min)(Y0 + 1, H - 1);
                const float Fx = X - X0, Fy = Y - Y0;
                const float* A = &Rgba[((size_t)Y0 * W + X0) * 4];
                const float* B = &Rgba[((size_t)Y0 * W + X1) * 4];
                const float* C = &Rgba[((size_t)Y1 * W + X0) * 4];
                const float* D = &Rgba[((size_t)Y1 * W + X1) * 4];
                for (int K = 0; K < 3; K++)
                    Out[K] = (A[K] * (1 - Fx) + B[K] * Fx) * (1 - Fy) + (C[K] * (1 - Fx) + D[K] * Fx) * Fy;
            }
        };

        // The image's faces, mip Mip (or its last), as linear floats (SkyTexels): a cube's six (D3D's order: +X,
        // -X, +Y, -Y, +Z, -Z) for Cube, a 2D image's one for Dome; false when it is not that
        bool Faces(const void* Dds, size_t Size, const SkyLook& Look, std::vector<Face>& Out, SkyPanorama& R, uint32_t Mip = 0)
        {
            using namespace DirectX;
            TexMetadata Meta;
            ScratchImage Img;
            if (FAILED(LoadFromDDSMemory(static_cast<const uint8_t*>(Dds), Size, DDS_FLAGS_NONE, &Meta, Img))) return false;
            R.Format = std::to_string((int)Meta.format);
            const bool Cube = Meta.IsCubemap() && Meta.arraySize >= 6 && Meta.width == Meta.height;
            R.Fits = Look.Mapping == SkyMapping::Cube ? Cube : !Cube && Meta.dimension == TEX_DIMENSION_TEXTURE2D && Meta.depth == 1;
            if (!R.Fits) return false;
            R.Size = (uint32_t)Meta.width;
            const bool Float = FormatDataType(Meta.format) == FORMAT_TYPE_FLOAT;
            R.Hdr = Float || Look.Texels == SkyTexels::OverAlpha;
            Out.resize(Cube ? 6 : 1);
            for (size_t F = 0; F < Out.size(); F++)
            {
                const DirectX::Image* I = Img.GetImage((std::min)((size_t)Mip, Meta.mipLevels - 1), F, 0);
                if (!I) return false;
                ScratchImage Raw, Linear;
                const DirectX::Image* From = I;
                if (IsCompressed(I->format))
                {
                    if (FAILED(Decompress(*I, Float ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_UNKNOWN, Raw))) return false;
                    From = Raw.GetImage(0, 0, 0);
                }
                // an 8-bit sky read as sRGB (Auto): sRGB in, linear out; the others as stored
                const TEX_FILTER_FLAGS Filter = !Float && Look.Texels == SkyTexels::Auto ? TEX_FILTER_SRGB_IN : TEX_FILTER_DEFAULT;
                if (From->format == DXGI_FORMAT_R32G32B32A32_FLOAT)
                {
                    if (FAILED(Linear.InitializeFromImage(*From))) return false;
                }
                else if (FAILED(Convert(*From, DXGI_FORMAT_R32G32B32A32_FLOAT, Filter | TEX_FILTER_FORCE_NON_WIC, TEX_THRESHOLD_DEFAULT, Linear)))
                    return false;
                const DirectX::Image* L = Linear.GetImage(0, 0, 0);
                Face& Fc = Out[F];
                Fc.W = (uint32_t)L->width, Fc.H = (uint32_t)L->height;
                Fc.Rgba.resize((size_t)Fc.W * Fc.H * 4);
                for (uint32_t Y = 0; Y < Fc.H; Y++)
                    std::memcpy(&Fc.Rgba[(size_t)Y * Fc.W * 4], L->pixels + Y * L->rowPitch, (size_t)Fc.W * 16);
                for (size_t K = 0; K < Fc.Rgba.size(); K += 4)
                {
                    float* T = &Fc.Rgba[K];
                    float A = Look.Scale;
                    if (Float) {}
                    else if (Look.Texels == SkyTexels::Squared) T[0] *= T[0], T[1] *= T[1], T[2] *= T[2];
                    else if (Look.Texels == SkyTexels::TimesAlpha)
                        for (int X = 0; X < 3; X++) T[X] = T[X] * T[3] * T[X] * T[3];
                    else if (Look.Texels == SkyTexels::OverAlpha) A /= T[3] + 1e-6f;
                    else if (Look.Texels == SkyTexels::StoredTimesAlpha) A *= T[3];
                    T[0] *= A, T[1] *= A, T[2] *= A;
                    if (Look.Tinted)
                    {
                        const float C[3] = { T[0], T[1], T[2] };
                        const float* M = Look.Tint;
                        for (int X = 0; X < 3; X++) T[X] = (std::max)(0.0f, C[0] * M[X] + C[1] * M[3 + X] + C[2] * M[6 + X]);
                    }
                }
            }
            return true;
        }

        // The cube's texel toward D (D3D's cube lookup: the major axis picks the face, the two
        // others its s, t)
        void Lookup(const std::vector<Face>& F, const float* D, float* Out)
        {
            const float X = D[0], Y = D[1], Z = D[2];
            const float Ax = std::fabs(X), Ay = std::fabs(Y), Az = std::fabs(Z);
            int I;
            float Ma, Sc, Tc;
            if (Ax >= Ay && Ax >= Az) I = X > 0 ? 0 : 1, Ma = Ax, Sc = X > 0 ? -Z : Z, Tc = -Y;
            else if (Ay >= Az) I = Y > 0 ? 2 : 3, Ma = Ay, Sc = X, Tc = Y > 0 ? Z : -Z;
            else I = Z > 0 ? 4 : 5, Ma = Az, Sc = Z > 0 ? X : -X, Tc = -Y;
            F[I].Sample((Sc / Ma + 1) * 0.5f, (Tc / Ma + 1) * 0.5f, Out);
        }

        // WWII's dome toward D (a unit vector): sky_c's vertex shader turns the view a quarter
        // (x, y) -> (-y, x), its pixel shader projects it
        void Dome(const Face& F, const float* D, float* Out)
        {
            const float X = -D[1], Y = D[0], Z = D[2];
            const float Q = 1 + std::fabs(0.919831f * Z + 0.080169f);
            F.Sample(X * 0.5f / Q + 0.5f, Y * 0.5f / Q + 0.5f, Out);
        }

        // A panorama's texel toward D (a unit vector), across its seam too
        void LatLong(const Face& F, const float* D, float Span, float* Out)
        {
            const float U = 0.5f - (std::atan2(D[1], D[0]) / (2 * Pi)), V = std::min(std::acos(std::clamp(D[2], -1.0f, 1.0f)) / Pi * Span, 1.0f);
            const float Half = 0.5f / F.W;
            if (U >= Half && U <= 1 - Half) return F.Sample(U, V, Out);
            float First[3], Last[3];
            F.Sample(Half, V, First), F.Sample(1 - Half, V, Last);
            const float T = 0.5f + ((U < 0.5f ? U : U - 1) * F.W);   // from the last texel's centre to the first's
            for (int K = 0; K < 3; K++) Out[K] = (Last[K] * (1 - T)) + (First[K] * T);
        }

        // An unfolded octahedron's texel toward D (SkyMapping::Octahedral)
        void Octahedral(const Face& F, const SkyLook& Look, const float* D, float* Out)
        {
            const float Z = Look.Upper ? std::fabs(D[2]) : D[2];
            const float S = std::fabs(D[0]) + std::fabs(D[1]) + std::fabs(Z);
            const float X = D[0] / S, Y = D[1] / S;
            float U = (Z >= 0 ? Y - X + 1 : X - Y + 1) * 0.5f, V = (X + Y + 1) * 0.5f;
            if (!Look.Upper)
            {
                U = U * 0.5f + (Z >= 0 ? 0.0f : 0.5f);
                const float In[2] = { Look.Inset[0] + Look.InsetTexels[0] / F.W, Look.Inset[1] + Look.InsetTexels[1] / F.H };
                U = U * (1 - 2 * In[0]) + In[0], V = V * (1 - 2 * In[1]) + In[1];
            }
            F.Sample(U, V, Out);
        }

        // The panorama of the faces, W x W / 2 RGBA floats, as Look turns and flips them
        std::vector<float> PanoramaOf(const std::vector<Face>& F, const SkyLook& Look, uint32_t W)
        {
            const uint32_t H = W / 2;
            std::vector<float> Pixels((size_t)W * H * 4);
            const float Cos = std::cos(Look.Turn * Pi / 180), Sin = std::sin(Look.Turn * Pi / 180);
            for (uint32_t J = 0; J < H; J++)
            {
                // Blender's environment texture: u = 0.5 - azimuth / 2pi (azimuth from +X toward +Y),
                // v = 0.5 + elevation / pi (the file's first row is v = 1, straight up)
                const float Elevation = (0.5f - (J + 0.5f) / H) * Pi;
                for (uint32_t I = 0; I < W; I++)
                {
                    const float Azimuth = (0.5f - (I + 0.5f) / W) * 2 * Pi;
                    const float G[3] = { std::cos(Elevation) * std::cos(Azimuth), std::cos(Elevation) * std::sin(Azimuth), std::sin(Elevation) };
                    // the sky turned by Turn: what is seen toward G is the image's toward G turned back
                    const float Back[3] = { Cos * G[0] + Sin * G[1], -Sin * G[0] + Cos * G[1], Look.Flip ? -G[2] : G[2] };
                    float* P = &Pixels[((size_t)J * W + I) * 4];
                    if (F.size() == 6) Lookup(F, Back, P);
                    else if (Look.Mapping == SkyMapping::LatLong) LatLong(F[0], Back, Look.Span, P);
                    else if (Look.Mapping == SkyMapping::Octahedral) Octahedral(F[0], Look, Back, P);
                    else Dome(F[0], Back, P);
                    P[3] = 1;
                }
            }
            return Pixels;
        }
    }

    bool RgbPng(const std::vector<uint8_t>& Rgb, uint32_t W, uint32_t H, std::vector<uint8_t>& Png)
    {
        Png.clear();
        if (W == 0 || H == 0 || Rgb.size() != (size_t)W * H * 3) return false;
        const auto Append = [](void* Context, void* Data, int Bytes) {
            auto* V = static_cast<std::vector<uint8_t>*>(Context);
            V->insert(V->end(), static_cast<uint8_t*>(Data), static_cast<uint8_t*>(Data) + Bytes);
        };
        return stbi_write_png_to_func(Append, &Png, (int)W, (int)H, 3, Rgb.data(), (int)W * 3) != 0 && !Png.empty();
    }

    bool StoredTexels(const void* Dds, size_t Size, uint32_t& W, uint32_t& H, std::vector<float>& Rgba)
    {
        SkyLook Look;
        Look.Mapping = SkyMapping::Dome, Look.Texels = SkyTexels::Stored;   // a 2D image
        SkyPanorama R;
        std::vector<Face> F;
        if (Dds == nullptr || Size == 0 || !Faces(Dds, Size, Look, F, R)) return false;
        W = F[0].W, H = F[0].H, Rgba = std::move(F[0].Rgba);
        return !Rgba.empty();
    }

    bool CubePanoramaPng(const void* Dds, size_t Size, uint32_t Mip, std::vector<uint8_t>& Png, float* Most, float* Up)
    {
        Png.clear();
        SkyLook Look;
        Look.Texels = Most ? SkyTexels::OverAlpha : SkyTexels::Stored;
        SkyPanorama R;
        std::vector<Face> F;
        if (Dds == nullptr || Size == 0 || !Faces(Dds, Size, Look, F, R, Mip) || F.size() != 6) return false;
        if (Up)
        {
            const float Above[3] = { 0, 0, 1 };
            Lookup(F, Above, Up);
        }
        const uint32_t W = std::clamp(F[0].W * 4, 64u, 1024u), H = W / 2;
        std::vector<float> Pixels = PanoramaOf(F, Look, W);
        if (Most)
        {
            *Most = 1e-3f;
            for (size_t K = 0; K < Pixels.size(); K++)
                if (K % 4 != 3) *Most = (std::max)(*Most, (std::min)(Pixels[K], 64.0f));
            for (float& V : Pixels) V = std::sqrt((std::max)(0.0f, V) / *Most);
        }
        std::vector<uint8_t> Rgb((size_t)W * H * 3);
        for (size_t K = 0; K < (size_t)W * H; K++)
            for (int C = 0; C < 3; C++) Rgb[K * 3 + C] = (uint8_t)std::lround(std::clamp(Pixels[K * 4 + C], 0.0f, 1.0f) * 255);
        return RgbPng(Rgb, W, H, Png);
    }

    bool CubePanorama(const void* Dds, size_t Size, SkyTexels Texels, uint32_t Mip, uint32_t W, std::vector<float>& Rgb)
    {
        SkyLook Look;
        Look.Texels = Texels;
        SkyPanorama R;
        std::vector<Face> F;
        if (Dds == nullptr || Size == 0 || !Faces(Dds, Size, Look, F, R, Mip) || F.size() != 6) return false;
        const std::vector<float> Pixels = PanoramaOf(F, Look, W);
        Rgb.clear();
        for (size_t K = 0; K < Pixels.size(); K++)
            if (K % 4 != 3) Rgb.push_back(Pixels[K]);
        return true;
    }

    bool ReflectionAtlas::Add(const void* Dds, size_t Size, int Texels, uint32_t Mip)
    {
        std::vector<float> One;
        const bool Read = CubePanorama(Dds, Size, (SkyTexels)Texels, Mip, Width, One);
        One.resize((size_t)Width * Height * 3);
        Rgb.insert(Rgb.end(), One.begin(), One.end());
        return Read;
    }

    WorldspawnSky SkyOfWorldspawn(const MapScene& Scene)
    {
        WorldspawnSky Out;
        std::vector<Entity> Ents;
        if (Scene.MapEnts.empty() || !ParseEntities(Scene.MapEnts, Ents)) return Out;
        for (const Entity& E : Ents)
        {
            // the keys by name, a numbered one (MW3 on) named by the level's key table
            Entity Named;
            for (const auto& [K, V] : E)
            {
                const auto It = Scene.EntityKeys.find(K);
                Named[It == Scene.EntityKeys.end() ? K : ExportNaming::Lower(It->second)] = V;
            }
            const auto Class = Named.find("classname");
            if (Class == Named.end() || Class->second != "worldspawn") continue;
            EntityFloats(Named, "skyrotation", &Out.Turn, 1);
            if (float Angles[3]; EntityFloats(Named, "sundirection", Angles, 3))
            {
                float Axis[9];
                AnglesToAxis(Angles, Axis);
                Out.HasSun = true;
                for (int K = 0; K < 3; K++) Out.Sun[K] = Axis[K];
            }
            break;
        }
        return Out;
    }

    std::string SkyCubeOfModel(const MapScene& Scene, SkyLook& Look)
    {
        const auto Model = Scene.Models.find(Scene.Sky.Model);
        if (Scene.Sky.Model.empty() || Model == Scene.Models.end()) return std::string();
        for (const Surface& S : Model->second.Surfaces)
        {
            const auto M = Scene.Materials.find(S.Material);
            if (M == Scene.Materials.end()) continue;
            const Material& Mat = M->second;
            const std::string Techset = ExportNaming::Lower(Mat.Techset);
            if (Techset.find("skycube") == std::string::npos && Techset.find("sky_cube") == std::string::npos) continue;
            const std::string Cube = !Mat.ColorMap.empty() ? Mat.ColorMap : Mat.Textures.empty() ? std::string() : Mat.Textures.front().Image;
            if (Cube.empty()) continue;
            Look.Texels = SkyTexels::Squared;
            Look.OfModel = true;
            float Clouds = 1;
            bool Parm = false;
            // MaterialConstantDef: name hash u32, name char[12], float4
            const std::vector<uint8_t> None;
            const std::vector<uint8_t>& B = Mat.Constants.empty() ? None : Mat.Constants[0];
            for (size_t At = 0; At + 0x20 <= B.size(); At += 0x20)
            {
                const std::string Name(reinterpret_cast<const char*>(B.data() + At + 4), 12);
                float V[4];
                std::memcpy(V, B.data() + At + 0x10, 16);
                if (Name.compare(0, 12, "skyBoxRotati") == 0)
                {
                    // (sin, cos, -sin, size): the vertex shader turns the view by it, and reads the
                    // cube upside down when the size is negative (a cube holding two skies)
                    Look.Turn = -std::atan2(V[0], V[1]) * 180 / Pi;
                    Look.Flip = V[3] < 0;
                }
                else if (Name.compare(0, 12, "skyColorParm") == 0)
                {
                    Look.Texels = V[0] > 0 ? SkyTexels::OverAlpha : SkyTexels::Squared;
                    Look.Scale = V[1];
                    Parm = true;
                }
                else if (Name.compare(0, 12, "cloudsHeight") == 0)
                    Clouds = V[2];   // mc_sky_cubemap_hdr's brightness (Black Ops; its pixel shader: c20.z)
            }
            if (!Parm && Clouds > 0) Look.Scale *= Clouds;
            return Cube;
        }
        return std::string();
    }

    std::filesystem::path SkyPanoramaFile(const std::filesystem::path& MapDir, const std::string& Image)
    {
        return MapDir / "textures" / (ExportNaming::SafeFileName(Image) + "_sky.hdr");
    }

    SkyPanorama WriteSkyPanorama(const void* Dds, size_t Size, const std::string& Out, const SkyLook& Look)
    {
        SkyPanorama R;
        std::vector<Face> F;
        R.Seen = Dds != nullptr && Size > 0;
        if (!R.Seen || !Faces(Dds, Size, Look, F, R)) return R;
        // a cube: four faces around the horizon (the width four faces'); a dome: its rim (about
        // three widths), two kept; a panorama: its own; at most 4096, the height half
        R.Width = std::clamp(R.Size * (F.size() == 6 ? 4 : Look.Mapping == SkyMapping::LatLong ? 1 : 2), 64u, 4096u);
        const uint32_t W = R.Width, H = W / 2;
        const std::vector<float> Pixels = PanoramaOf(F, Look, W);
        // the brightest region above the horizon (a sky mirrored below it has the sun there too):
        // the mean direction of the texels within 10% of the brightest
        const auto Lum = [&](size_t K) { return Pixels[K * 4] * 0.2126f + Pixels[K * 4 + 1] * 0.7152f + Pixels[K * 4 + 2] * 0.0722f; };
        float Top = 0;
        for (size_t K = 0; K < (size_t)W * (H / 2); K++) Top = (std::max)(Top, Lum(K));
        double Sum[3] = { 0, 0, 0 };
        for (uint32_t J = 0; J < H / 2; J++)
        {
            const float E = (0.5f - (J + 0.5f) / H) * Pi;
            for (uint32_t I = 0; I < W; I++)
                if (Lum((size_t)J * W + I) >= 0.9f * Top)
                {
                    const float A = (0.5f - (I + 0.5f) / W) * 2 * Pi;
                    // (each texel weighs its solid angle)
                    Sum[0] += std::cos(E) * std::cos(E) * std::cos(A), Sum[1] += std::cos(E) * std::cos(E) * std::sin(A), Sum[2] += std::cos(E) * std::sin(E);
                }
        }
        const double Len = std::sqrt(Sum[0] * Sum[0] + Sum[1] * Sum[1] + Sum[2] * Sum[2]);
        for (int K = 0; K < 3 && Len > 0; K++) R.Bright[K] = (float)(Sum[K] / Len);
        std::error_code Ec;
        std::filesystem::create_directories(std::filesystem::path(Out).parent_path(), Ec);
        R.Written = ExportWriters::WritePixels(Pixels.data(), W, H, true, Out);
        return R;
    }

    SkyPanorama SkyFromCube(const void* Dds, size_t Size, const std::string& Out, const SkyLook& Look)
    {
        if (SkyPanorama Done = SkyResult(Out); Done.Seen) return Done;
        const SkyPanorama R = WriteSkyPanorama(Dds, Size, Out, Look);
        std::lock_guard<std::mutex> G(ResultLock);
        Results()[ExportNaming::Lower(Out)] = R;
        return R;
    }

    void WatchSky(const std::string& ImageFile, const std::string& Out, const SkyLook& Look)
    {
        ExportWriters::WatchImage(ImageFile, [Out, Look](const XImageDDS& Dds) {
            const SkyPanorama R = WriteSkyPanorama(Dds.DataBuffer, Dds.DataSize, Out, Look);
            std::lock_guard<std::mutex> G(ResultLock);
            Results()[ExportNaming::Lower(Out)] = R;
        });
    }

    SkyPanorama SkyResult(const std::string& Out)
    {
        std::lock_guard<std::mutex> G(ResultLock);
        const auto It = Results().find(ExportNaming::Lower(Out));
        return It == Results().end() ? SkyPanorama() : It->second;
    }

    SkyPanorama SkyFromFile(const std::string& ImageFile, const std::string& Out, const SkyLook& Look)
    {
        if (SkyPanorama Done = SkyResult(Out); Done.Seen) return Done;
        if (ExportNaming::Lower(std::filesystem::path(ImageFile).extension().string()) != ".dds") return SkyPanorama();
        std::ifstream In(std::filesystem::path(ImageFile), std::ios::binary);
        const std::vector<char> Bytes((std::istreambuf_iterator<char>(In)), std::istreambuf_iterator<char>());
        return SkyFromCube(Bytes.data(), Bytes.size(), Out, Look);
    }
}
