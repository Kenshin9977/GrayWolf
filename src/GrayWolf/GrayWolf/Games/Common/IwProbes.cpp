#include "stdafx.h"

#include "Games/Common/IwProbes.h"

#include "Games/Common/BakedPages.h"

#include <DirectXTex.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <set>

namespace
{
    template <class T> T Get(const uint8_t* P)
    {
        T V;
        std::memcpy(&V, P, sizeof V);
        return V;
    }

    // An octahedral image of Side texels (its centre straight up, a column along +X, a row along +Y; a border of
    // 4 texels in 256 around it, where its edges meet: checked on 84 images) as a panorama
    // Width x Width / 2 laid as CubePanorama's
    void Unfold(const std::vector<float>& Texels, uint32_t Side, uint32_t Width, std::vector<float>& Rgb)
    {
        constexpr float Pi = 3.14159265f;
        const uint32_t Height = Width / 2;
        const float Border = Side / 64.0f, Inner = Side - 2 * Border;
        Rgb.resize((size_t)Width * Height * 3);
        for (uint32_t J = 0; J < Height; J++)
            for (uint32_t I = 0; I < Width; I++)
            {
                const float Up = (0.5f - (J + 0.5f) / Height) * Pi, Round = (0.5f - (I + 0.5f) / Width) * 2 * Pi;
                const float D[3] = { std::cos(Up) * std::cos(Round), std::cos(Up) * std::sin(Round), std::sin(Up) };
                const float Sum = std::abs(D[0]) + std::abs(D[1]) + std::abs(D[2]);
                float X = D[0] / Sum, Y = D[1] / Sum;
                if (D[2] < 0)
                {
                    const float Wrapped = (1 - std::abs(Y)) * (X < 0 ? -1.0f : 1.0f);
                    Y = (1 - std::abs(X)) * (Y < 0 ? -1.0f : 1.0f), X = Wrapped;
                }
                const float U = std::clamp(Border + (X + 1) / 2 * Inner - 0.5f, 0.0f, Side - 1.0f), V = std::clamp(Border + (Y + 1) / 2 * Inner - 0.5f, 0.0f, Side - 1.0f);
                const uint32_t U0 = (uint32_t)U, V0 = (uint32_t)V, U1 = (std::min)(U0 + 1, Side - 1), V1 = (std::min)(V0 + 1, Side - 1);
                const float Fu = U - U0, Fv = V - V0;
                float* Out = &Rgb[((size_t)J * Width + I) * 3];
                for (int K = 0; K < 3; K++)
                {
                    const auto T = [&](uint32_t A, uint32_t B) { return Texels[((size_t)B * Side + A) * 4 + K]; };
                    Out[K] = ((T(U0, V0) * (1 - Fu) + T(U1, V0) * Fu) * (1 - Fv) + (T(U0, V1) * (1 - Fu) + T(U1, V1) * Fu) * Fv);
                }
            }
    }

    // A record's boxes (0x12c bytes each from 0x30, five places, zero when free): the first is the probe's box, the
    // others are listed with its values
    void Boxes(const uint8_t* R, Maps::Look::ReflectionProbe& P)
    {
        constexpr uint32_t First = 0x30, Size = 300, Most = 5;
        float Feather[6];
        for (uint32_t N = 0; N < Most; N++)
        {
            float Center[3], Axis[9], Half[3];
            const uint8_t* B = R + First + N * Size;
            std::memcpy(Center, B + 4, 12), std::memcpy(Axis, B + 0x10, 36), std::memcpy(Half, B + 0x34, 12), std::memcpy(Feather, B + 0x40, 24);
            if (Half[0] == 0 && Half[1] == 0 && Half[2] == 0) continue;
            if (!P.HasBox)
            {
                P.HasBox = true;
                std::memcpy(P.Center, Center, 12), std::memcpy(P.Axis, Axis, 36), std::memcpy(P.Half, Half, 12);
                P.About.Set("fade_distances", Feather, 6, "inches", true);
                continue;
            }
            Maps::Look::Section Box;
            Box.Set("center", Center, 3).Set("half", Half, 3).Set("axis", Axis, 9).Set("fade_distances", Feather, 6);
            P.About.Values["more_boxes"].push_back(Box.Values);
        }
    }
}

void IwProbes::Read(Maps::Look& Out, const Layout& L, uint64_t World, const std::vector<uint64_t>& Zones, const Locate& At, const Object& Fetch,
                    std::map<std::string, size_t>& Counters)
{
    const uint8_t* Head = At(World + (uint64_t)L.World, 0x90);
    const uint32_t Count = Head ? Get<uint32_t>(Head + 0x40) : 0;
    const uint8_t* Places = Count && Count < 0x10000 ? At(Get<uint64_t>(Head + 8), (uint64_t)Count * L.ProbeSize) : nullptr;
    if (!Places) return;

    struct Held { const uint8_t *Record, *Image; };
    std::vector<Held> Has(Count, Held{});
    const auto Name = [](const uint8_t* P) { return std::pair{ Get<uint64_t>(P), Get<uint64_t>(P + 8) }; };
    std::map<std::pair<uint64_t, uint64_t>, uint32_t> Named;
    for (uint32_t K = 0; K < Count; K++) Named.emplace(Name(Places + (size_t)K * L.ProbeSize), K);
    for (const uint64_t Address : Zones)
    {
        const uint8_t* Z = Address ? At(Address, 0x28) : nullptr;
        const uint32_t N = Z ? Get<uint16_t>(Z) : 0;
        if (!N) continue;
        const uint8_t* Records = At(Get<uint64_t>(Z + 0x18), (uint64_t)N * L.RecordSize);
        const uint32_t Pictures = Get<uint32_t>(Z + 8);
        const uint8_t* Images = Pictures ? At(Get<uint64_t>(Z + 0x20), (uint64_t)Pictures * L.ImageSize) : nullptr;
        // records of one number (the low 24 bits of 0x20) share an image: the images are in the numbers' order
        std::set<uint32_t> Numbers;
        const auto Number = [&](uint32_t K) { return Get<uint32_t>(Records + (size_t)K * L.RecordSize + 0x20) & 0xffffff; };
        for (uint32_t K = 0; Records && K < N; K++) Numbers.insert(Number(K));
        if (Numbers.size() != Pictures) Counters["map_probes_images_unordered"]++, Images = nullptr;
        for (uint32_t K = 0; Records && K < N; K++)
        {
            const uint8_t* R = Records + (size_t)K * L.RecordSize;
            // found by its names; the record of the map's own zone, one for the whole of it, has none and is the first's
            const auto Found = Named.find(Name(R));
            const uint32_t Which = Found != Named.end() ? Found->second : Name(R) == std::pair<uint64_t, uint64_t>{} ? 0 : Count;
            if (Which >= Count)
            {
                Counters["map_probes_unmatched"]++;
                continue;
            }
            const auto Rank = (size_t)std::distance(Numbers.begin(), Numbers.find(Number(K)));
            Has[Which] = { R, Images ? Images + Rank * L.ImageSize : nullptr };
        }
    }
    std::set<std::array<float, 3>> Listed;
    for (uint32_t K = 0; K < Count; K++)
    {
        const uint8_t* Place = Places + (size_t)K * L.ProbeSize;
        // (the last ones are others over again, without a record)
        if (const std::array<float, 3> Spot{ Get<float>(Place + 0x10), Get<float>(Place + 0x14), Get<float>(Place + 0x18) };
            !Listed.insert(Spot).second && !Has[K].Record)
            continue;
        Maps::Look::ReflectionProbe P;
        P.Name = std::format("{:016x}", Get<uint64_t>(Place));
        std::memcpy(P.Origin, Place + 0x10, 12);
        float Angles[3];
        std::memcpy(Angles, Place + 0x1c, 12);
        P.About.Set("angles", Angles, 3, "degrees", true);
        if (const uint8_t* R = Has[K].Record)
        {
            if (Name(R) == std::pair<uint64_t, uint64_t>{}) P.About.Flag("global", true, true);
            Boxes(R, P);
            P.About.Set("flags", (float)(Get<uint32_t>(R + 0x20) >> 24));
            // (the harmonics the world keeps of each probe are its image's times this; the image is in the lightmaps' unit)
            P.About.Set("harmonics_scale", Get<float>(R + 0xec), "", true);
            const uint8_t* I = Has[K].Image;
            // streamed by its key, or in the zone at its pointer
            const uint32_t Size = I ? Get<uint32_t>(I + 0x10) : 0;
            const uint8_t* InZone = I && Get<uint64_t>(I) ? At(Get<uint64_t>(I), Size) : nullptr;
            const uint64_t Key = I && !InZone ? Get<uint64_t>(I + 8) : 0;
            // (kept as harmonics alone, or its image is of a kind not read)
            if (!Size) Counters["map_probes_no_image"]++;
            else if (Get<uint32_t>(I + 0x18) != L.ImageFormat) Counters["map_probes_image_other"]++;
            uint32_t Side = 8;
            while (Side * Side * 4 <= Size) Side *= 2;   // (its smaller copies follow: a third of it at most)
            if ((InZone || (Key != 0 && Fetch)) && Get<uint32_t>(I + 0x18) == L.ImageFormat && Side * Side <= Size)
            {
                P.Width = Side * 2;
                P.Load = [Fetch, InZone, Size, Key, Side](Maps::Look::ReflectionProbe& To) {
                    uint32_t Got = Size;
                    const auto Data = InZone ? nullptr : Fetch(Key, Got);
                    const BakedPages::Image Image{ DXGI_FORMAT_BC6H_UF16, Side, Side, 1, InZone ? InZone : Data.get(), Got };
                    std::vector<float> Texels;
                    std::string Why;
                    if (!Image.Pixels || !BakedPages::Texels(Image, Texels, Why)) return false;
                    Unfold(Texels, Side, To.Width, To.Rgb);
                    return true;
                };
            }
        }
        else Counters["map_probes_without_zone"]++;
        Out.Probes.push_back(std::move(P));
    }
}
