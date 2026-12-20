#include "stdafx.h"

#include "FxPreviewSim.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>

namespace FxPreview
{
namespace
{
    constexpr float Pi = 3.14159265358979f;
    constexpr float GravityUnits = 800.0f;   // units/s^2 the gravity range is a fraction of

    // the randoms a particle draws, by what they decide
    enum Key : uint32_t
    {
        KLife = 1, KDelay, KCount, KOrigin0, KOrigin1, KOrigin2, KOffsetDir0, KOffsetDir1, KOffsetRadius, KOffsetYaw,
        KOffsetHeight, KVel0, KVel1, KVel2, KAngle0, KAngle1, KAngle2, KAngVel0, KAngVel1, KAngVel2, KGravity,
        KColor, KSize0, KSize1, KRotation, KInitialRotation, KScale, KAtlas, KMaterial, KModel, KChild, KEmit,
        KChildSeed, KSparkSpeed, KSparkDir0, KSparkDir1, KBounce,
        // after the spark fountain's bounces (KBounce + 8): what came later
        KMeshTri = KBounce + 16, KMeshU, KMeshV, KPos0, KPos1, KPos2, KElastic, KSimScale,
    };

    uint64_t Mix(uint64_t X)
    {
        X += 0x9e3779b97f4a7c15ull;
        X = (X ^ (X >> 30)) * 0xbf58476d1ce4e5b9ull;
        X = (X ^ (X >> 27)) * 0x94d049bb133111ebull;
        return X ^ (X >> 31);
    }

    struct Rng
    {
        uint64_t Base;
        Rng(uint32_t Seed, uint32_t Elem, int64_t Seq) : Base(Mix(Mix(((uint64_t)Seed << 32) ^ Elem) ^ (uint64_t)Seq)) {}
        float operator()(uint32_t K) const { return (float)((Mix(Base ^ ((uint64_t)K * 0x632be59bd9b4e019ull)) >> 40) * (1.0 / 16777216.0)); }
        uint32_t Bits(uint32_t K) const { return (uint32_t)Mix(Base ^ ((uint64_t)K * 0x632be59bd9b4e019ull)); }
    };

    using Vec = std::array<float, 3>;
    Vec Add(const Vec& A, const Vec& B) { return { A[0] + B[0], A[1] + B[1], A[2] + B[2] }; }
    Vec Sub(const Vec& A, const Vec& B) { return { A[0] - B[0], A[1] - B[1], A[2] - B[2] }; }
    Vec Mul(const Vec& A, float S) { return { A[0] * S, A[1] * S, A[2] * S }; }
    float Dot(const Vec& A, const Vec& B) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }
    Vec Cross(const Vec& A, const Vec& B) { return { A[1] * B[2] - A[2] * B[1], A[2] * B[0] - A[0] * B[2], A[0] * B[1] - A[1] * B[0] }; }
    float Length(const Vec& A) { return std::sqrt(Dot(A, A)); }
    Vec Normalized(const Vec& A, const Vec& Fallback)
    {
        const float L = Length(A);
        return L > 1e-6f ? Mul(A, 1.0f / L) : Fallback;
    }

    // a frame: origin and axes (rows: forward, left, up)
    struct Orient
    {
        Vec O{};
        Vec A[3] = { Vec{ 1, 0, 0 }, Vec{ 0, 1, 0 }, Vec{ 0, 0, 1 } };
        Vec ToWorld(const Vec& L) const { return Add(O, Dir(L)); }
        Vec Dir(const Vec& L) const { return Add(Add(Mul(A[0], L[0]), Mul(A[1], L[1])), Mul(A[2], L[2])); }
    };

    // the CoD angles (pitch, yaw, roll) as axes in a frame
    void AnglesToAxis(const float* Ang, const Orient& F, Vec Out[3])
    {
        const float Cy = std::cos(Ang[1]), Sy = std::sin(Ang[1]), Cp = std::cos(Ang[0]), Sp = std::sin(Ang[0]);
        const float Cr = std::cos(Ang[2]), Sr = std::sin(Ang[2]);
        Out[0] = F.Dir({ Cp * Cy, Cp * Sy, -Sp });
        Out[1] = F.Dir({ Sr * Sp * Cy - Cr * Sy, Sr * Sp * Sy + Cr * Cy, Sr * Cp });
        Out[2] = F.Dir({ Cr * Sp * Cy + Sr * Sy, Cr * Sp * Sy - Sr * Cy, Cr * Cp });
    }

    // where a particle is, in the world, Age msec into a Life msec life
    struct Placement
    {
        Orient Frame;     // the frame its velocity graphs run in
        Vec Local{};      // its spawn origin in that frame
        Vec Offset{};     // the spawn offset, in the world (none when the frame is the offset's)
    };

    Vec PositionAt(const Element& E, const Rng& R, const Placement& P, float Life, float Age)
    {
        Age = std::clamp(Age, 0.0f, Life);
        if (!E.PositionGraph.empty())
        {
            // a vfx PositionGraph: the position itself, from the effect's origin
            const int N = std::max(1, (int)E.PositionGraph.size() - 1);
            const float Point = (Life > 0 ? Age / Life : 0.0f) * N;
            const int I = std::min(N - 1, (int)std::floor(Point));
            const float S = Point - I;
            const auto& A = E.PositionGraph[std::min<size_t>(I, E.PositionGraph.size() - 1)];
            const auto& B = E.PositionGraph[std::min<size_t>(I + 1, E.PositionGraph.size() - 1)];
            Vec L;
            for (int K = 0; K < 3; K++)
            {
                const float Rk = R(KPos0 + K);
                L[K] = A[K].At(Rk) + (B[K].At(Rk) - A[K].At(Rk)) * S;
            }
            return E.PositionWorld ? Add(P.Frame.O, L) : P.Frame.ToWorld(L);
        }
        Vec Local = P.Local, World{};
        const size_t Count = E.Velocity.size();
        if (Count >= 2 && Life > 0)
        {
            const int N = (int)Count - 1;
            const float Point = std::clamp(Age / Life, 0.0f, 1.0f) * N;
            const int I = std::min(N - 1, (int)std::floor(Point));
            const float S = Point - I, W1 = 0.5f * S * S, W0 = S - W1;
            const float Rnd[3] = { R(KVel0), R(KVel1), R(KVel2) };
            const auto Step = [&](int Frame, Vec& Out) {
                const VelocitySample& A = E.Velocity[I];
                const VelocitySample& B = E.Velocity[I + 1];
                for (int K = 0; K < 3; K++)
                    Out[K] += Life * (A.TotalDelta[Frame][K].At(Rnd[K]) + A.Velocity[Frame][K].At(Rnd[K]) * W0 +
                                      B.Velocity[Frame][K].At(Rnd[K]) * W1);
            };
            if (E.UseLocalVelocity) Step(0, Local);
            if (E.UseWorldVelocity) Step(1, World);
        }
        Vec Pos = Add(Add(P.Frame.ToWorld(Local), P.Offset), World);
        const float G = E.Gravity.At(R(KGravity)), Sec = Age / 1000.0f;
        Pos[2] -= 0.5f * G * GravityUnits * Sec * Sec;
        return Pos;
    }

    // the visual graphs at Age: colour, size, rotation, scale
    void VisualAt(const Element& E, const Rng& R, float Life, float Age, Particle& P)
    {
        if (E.Visual.empty()) return;
        const int N = std::max(1, (int)E.Visual.size() - 1);
        const float Norm = Life > 0 ? std::clamp(Age / Life, 0.0f, 1.0f) : 0.0f;
        const float Point = Norm * N;
        const int I = std::min(N - 1, (int)std::floor(Point));
        const float S = Point - I;
        const VisualSample& A = E.Visual[std::min<size_t>(I, E.Visual.size() - 1)];
        const VisualSample& B = E.Visual[std::min<size_t>(I + 1, E.Visual.size() - 1)];
        const float Rc = R(KColor);
        for (int K = 0; K < 4; K++)
        {
            const float From = A.ColorBase[K] * (1 - Rc) + A.ColorAmp[K] * Rc, To = B.ColorBase[K] * (1 - Rc) + B.ColorAmp[K] * Rc;
            P.Color[K] = From + (To - From) * S;
        }
        const float R0 = R(KSize0), R1 = E.NonUniformScale ? R(KSize1) : R0;
        P.Size[0] = A.Size[0].At(R0) + (B.Size[0].At(R0) - A.Size[0].At(R0)) * S;
        const int Second = E.NonUniformScale ? 1 : 0;
        P.Size[1] = A.Size[Second].At(R1) + (B.Size[Second].At(R1) - A.Size[Second].At(R1)) * S;
        const float Rr = R(KRotation), W1 = 0.5f * S * S, W0 = S - W1;
        P.Rotation = E.InitialRotation.At(R(KInitialRotation)) +
                     Life * (A.RotationTotal.At(Rr) + A.RotationDelta.At(Rr) * W0 + B.RotationDelta.At(Rr) * W1);
        const float Rs = R(KScale);
        P.Scale = A.Scale.At(Rs) + (B.Scale.At(Rs) - A.Scale.At(Rs)) * S;
        const auto Lerp = [&](const Range& X, const Range& Y) { return X.At(Rs) + (Y.At(Rs) - X.At(Rs)) * S; };
        P.LightIntensity = Lerp(A.LightIntensity, B.LightIntensity);
        P.LightRadius = Lerp(A.LightRadius, B.LightRadius);
        P.LightFov = Lerp(A.LightFov, B.LightFov);
        P.Intensity = Lerp(A.Intensity, B.Intensity);
        // a light's def where the graphs give nothing (the Infinity Ward games' spot lights)
        if (P.LightRadius <= 0 && E.Light.Reach > 0) P.LightRadius = E.Light.Reach;
        if (P.LightFov <= 0 && E.Light.HalfFov > 0) P.LightFov = 2 * E.Light.HalfFov;
        if (P.LightIntensity <= 0 && E.Light.Brightness > 0) P.LightIntensity = E.Light.Brightness;
    }

    // the atlas's cell Index, under its count
    void AtlasCell(const Element& E, int Index, float* Uv)
    {
        Uv[2] = 1.0f / E.AtlasCols;
        Uv[3] = 1.0f / E.AtlasRows;
        Uv[0] = (Index % E.AtlasCols) * Uv[2];
        Uv[1] = (float)(Index / E.AtlasCols) * Uv[3];   // the row: an integer
    }
    void AtlasAt(const Element& E, const Rng& R, int64_t Seq, float Life, float Age, float* Uv)
    {
        const int Count = E.AtlasCols * E.AtlasRows;
        if (Count <= 1)
        {
            Uv[0] = Uv[1] = 0;
            Uv[2] = Uv[3] = 1;
            return;
        }
        // any grid (Infinite Warfare's materials give their own), not only the power of two Treyarch's bits give
        int Index = E.AtlasStart == 1 ? (int)(R(KAtlas) * Count) : E.AtlasStart == 2 ? (int)(Seq % Count) : E.AtlasIndex;
        if (E.AtlasOverLife) Index += (int)(Count * (Life > 0 ? std::clamp(Age / Life, 0.0f, 1.0f) : 0.0f));
        else if (E.AtlasFps) Index += (int)(E.AtlasFps * Age / 1000.0f);
        if (E.AtlasLoopLimited && Index >= Count * std::max(1, E.AtlasLoops)) Index = Count - 1;
        AtlasCell(E, ((Index % Count) + Count) % Count, Uv);
    }

    float MaxOf(const Range& R) { return R.Base + std::max(0.0f, R.Amp); }
    // numbers a preview can draw: finite and within a hundred million units (a map is under a million)
    bool Finite(const float* V, int N)
    {
        for (int K = 0; K < N; K++)
            if (!std::isfinite(V[K]) || std::fabs(V[K]) > 1e8f) return false;
        return true;
    }
    float RangeInt(const Range& R, float Rnd)   // base + an integer in [0, amplitude]
    {
        return R.Base + std::floor((std::max(0.0f, R.Amp) + 1) * Rnd);
    }

    // A spark fountain's particle Age msec into its Life: its sparks (SparkFountain), each a tail
    // along its velocity, launched where the particle spawned, their cone around the way it
    // goes there (its velocity graphs' direction, not their speed: the def gives the sparks'),
    // falling, bouncing on the ground at Ground; a spark at rest is not drawn. False when the
    // particle cap was reached.
    bool Sparks(const Element& E, const Rng& R, uint32_t Seed, uint32_t Elem, int64_t Seq, const Placement& P, float Life, float Age,
                float Ground, size_t MaxParticles, Frame& Out)
    {
        const SparkFountain& F = *E.Fountain;
        if (F.Count <= 0) return true;
        const Vec From = PositionAt(E, R, P, Life, 0);
        const float Dt = std::min(1.0f, Life);
        const Vec Base = Mul(Sub(PositionAt(E, R, P, Life, Dt), From), 1.0f / Dt);   // units/msec
        const Vec Axis = Normalized(Base, P.Frame.A[0]);
        const Vec Other = std::fabs(Axis[2]) < 0.9f ? Vec{ 0, 0, 1 } : Vec{ 1, 0, 0 };
        const Vec U = Normalized(Cross(Other, Axis), Vec{ 0, 1, 0 }), W = Cross(Axis, U);
        // launched again every loop, each flight at most a loop and within the particle's life
        const float Loop = F.LoopTime >= 1.0f ? F.LoopTime : Life;
        const int64_t Cycle = (int64_t)std::floor(Age / Loop);
        const float T = Age - (float)Cycle * Loop, Flight = std::min(Loop, Life);
        if (T >= Flight || !std::isfinite(T)) return true;
        const float G = F.Gravity, Rest = std::max(0.0f, F.RestSpeed) / 1000.0f;
        // the boost: BoostFactor times faster at launch, back to its speed over BoostTime, linearly
        // (how far ahead it puts the spark, in msec of its own speed)
        float Boost = 0;
        if (F.BoostFactor > 1 && F.BoostTime > 0)
            Boost = (F.BoostFactor - 1) * (T < F.BoostTime ? T - T * T / (2 * F.BoostTime) : F.BoostTime * 0.5f);
        for (int K = 0; K < F.Count; K++)
        {
            if (Out.Particles.size() >= MaxParticles) return false;
            const Rng S(Seed, Elem ^ 0x5f0000u, Seq * 1000003 + Cycle * 4099 + K);
            // its direction within the cone: a uniform point of the sphere's cap ConeFrac of it
            const float C = 1 - 2 * F.ConeFrac * S(KSparkDir0), Sn = std::sqrt(std::max(0.0f, 1 - C * C)), A = 2 * Pi * S(KSparkDir1);
            const float Speed = F.VelMin + (F.VelMax - F.VelMin) * S(KSparkSpeed);
            Vec V = Mul(Add(Add(Mul(Axis, C), Mul(U, Sn * std::cos(A))), Mul(W, Sn * std::sin(A))), Speed);
            Vec O = Add(From, Mul(V, Boost));
            float Tl = T;
            bool Resting = false;
            // its flights from bounce to bounce: z = O.z + V.z t + G t^2 / 2 down to the ground
            for (int Bounce = 0; Bounce < 8; Bounce++)
            {
                const float H = O[2] - Ground;
                float Hit = -1;
                if (H >= 0 && G < 0) Hit = (-V[2] - std::sqrt(V[2] * V[2] - 2 * G * H)) / G;
                else if (H >= 0 && G == 0 && V[2] < 0) Hit = H / -V[2];
                if (!(Hit >= 0) || Hit > Tl) break;
                const float Keep = std::max(0.0f, F.BounceFrac + F.BounceRand * S(KBounce + Bounce));
                O = { O[0] + V[0] * Hit, O[1] + V[1] * Hit, Ground };
                V = { V[0] * Keep, V[1] * Keep, -(V[2] + G * Hit) * Keep };
                Tl -= Hit;
                if (Length(V) <= Rest || V[2] < 1e-4f)
                {
                    Resting = true;
                    break;
                }
            }
            if (Resting) continue;
            Vec Pos = Add(O, Mul(V, Tl));
            Pos[2] += 0.5f * G * Tl * Tl;
            Pos[2] = std::max(Pos[2], std::min(Ground, O[2]));
            const Vec Vel = { V[0], V[1], V[2] + G * Tl };
            Particle Q;
            Q.El = &E;
            Q.Type = ElemType::Tail;
            Q.Seed = S.Bits(KChildSeed + 100);
            if (!E.Materials.empty()) Q.Mat = &E.Materials[std::min<size_t>(E.Materials.size() - 1, (size_t)(S(KMaterial) * E.Materials.size()))];
            const Vec Dir = Normalized(Vel, Axis);
            for (int X = 0; X < 3; X++)
            {
                Q.Pos[X] = Pos[X];
                Q.Dir[X] = Dir[X];
                for (int L = 0; L < 3; L++) Q.Axis[X][L] = P.Frame.A[X][L];
            }
            VisualAt(E, S, Flight, T, Q);
            AtlasAt(E, S, K, Flight, T, Q.Uv);
            // a streak SparkLength long, as long as its path so far at first
            const float Streak = F.Length > 0 ? F.Length : 2 * Q.Size[1];
            Q.Size[1] = 0.5f * std::min(Streak, Length(Sub(Pos, From)));
            if (!Finite(Q.Pos, 3) || !Finite(Q.Size, 2) || !Finite(Q.Dir, 3)) continue;
            Out.Particles.push_back(Q);
        }
        return true;
    }

    // A trail's texture along it: once over it, or with its profile's def every RepeatDist units
    // of it and scrolled with the time (wrapped: not for an atlas frame)
    void TrailTexture(const Element& E, double Now, TrailStrip& S)
    {
        S.Def = E.Trail ? &*E.Trail : nullptr;
        const size_t N = S.Points.size();
        for (size_t K = 0; K < N; K++) S.Points[K].V = N > 1 ? (float)K / (N - 1) : 0.0f;
        if (!S.Def || S.Uv[2] < 1 || S.Uv[3] < 1) return;
        const float Repeat = S.Def->RepeatDist;
        const float Scroll = S.Def->ScrollTimeMsec ? (float)std::fmod(Now / S.Def->ScrollTimeMsec, 1.0) : 0.0f;
        if (Repeat <= 0 && Scroll == 0) return;
        float D = 0;
        for (size_t K = 0; K < N; K++)
        {
            if (K)
            {
                const auto& A = S.Points[K - 1].Pos;
                const auto& B = S.Points[K].Pos;
                D += Length(Vec{ B[0] - A[0], B[1] - A[1], B[2] - A[2] });
            }
            S.Points[K].V = (Repeat > 0 ? std::fmod(D / Repeat, 1024.0f) : S.Points[K].V) + Scroll;
        }
        S.Wrap = true;
    }

    // an element's spawns that may matter T msec into its effect's run: (sequence, spawn time),
    // those of the last Window msec (looping ones until LoopStop)
    struct Spawn { int64_t Seq; double At; };
    std::vector<Spawn> SpawnsOf(const Element& E, uint32_t Ei, uint32_t Seed, double T, double Window, double LoopStop)
    {
        std::vector<Spawn> Spawns;
        if (E.Group == SpawnGroup::Looping)
        {
            const Rng R0(Seed, Ei, -1);
            const double Delay = E.DelayMsec.At(R0(KDelay));
            const double Interval = std::max(1, E.IntervalMsec);
            const double Stop = std::min(LoopStop, T);
            int64_t First = (int64_t)std::floor((T - Window - Delay) / Interval);
            int64_t Last = (int64_t)std::floor((Stop - Delay) / Interval);
            First = std::max<int64_t>(0, First);
            if (E.LoopCount > 0) Last = std::min<int64_t>(Last, E.LoopCount - 1);
            First = std::max(First, Last - 20000);
            for (int64_t K = First; K <= Last; K++)
            {
                const Rng Rk(Seed, Ei, K * 64);
                const int Count = std::clamp((int)RangeInt(E.PerInterval, Rk(KCount)), 0, 64);
                for (int J = 0; J < Count; J++) Spawns.push_back({ K * 64 + J, Delay + K * Interval });
            }
        }
        else
        {
            const Rng R0(Seed, Ei, -1);
            const int Count = std::clamp((int)RangeInt(E.OneShotCount, R0(KCount)), 0, 4096);
            for (int J = 0; J < Count; J++)
            {
                const Rng Rj(Seed, Ei, J);
                Spawns.push_back({ J, E.DelayMsec.At(Rj(KDelay)) });
            }
        }
        return Spawns;
    }

    // where a particle spawns: its frame (the effect's, or for "offset" the spawn offset's
    // direction), its origin in it and its offset
    Placement PlaceParticle(const Element& E, const Rng& R, const Orient& Fx)
    {
        Placement P;
        P.Frame = Fx;
        for (int K = 0; K < 3; K++) P.Local[K] = E.Origin[K].At(R(KOrigin0 + K));
        if (!E.MeshArea.empty())
        {
            // a point of the mesh, its triangles picked by their area
            const float Pick = R(KMeshTri) * E.MeshArea.back();
            const size_t Tri = std::min(E.MeshArea.size() - 1, (size_t)(std::lower_bound(E.MeshArea.begin(), E.MeshArea.end(), Pick) - E.MeshArea.begin()));
            float U = R(KMeshU), V = R(KMeshV);
            if (U + V > 1) U = 1 - U, V = 1 - V;
            const float* T3 = &E.MeshTriangles[Tri * 9];
            Vec Pt;
            for (int K = 0; K < 3; K++) Pt[K] = T3[K] + U * (T3[3 + K] - T3[K]) + V * (T3[6 + K] - T3[K]);
            P.Offset = Fx.Dir(Pt);
        }
        else if (E.Shaped && E.Offset != SpawnOffset::None)
        {
            // the vfx shapes: a point of the shape, its axes kept by their signs, turned into the effect's frame
            Vec S;
            const float Rad = E.OffsetRadius.At(R(KOffsetRadius));
            if (E.Offset == SpawnOffset::Sphere)
            {
                const float Z = 2 * R(KOffsetDir0) - 1, A = 2 * Pi * R(KOffsetDir1), Rr = std::sqrt(std::max(0.0f, 1 - Z * Z));
                S = Mul(Vec{ Rr * std::cos(A), Rr * std::sin(A), Z }, Rad);
            }
            else
            {
                const float Yaw = 2 * Pi * R(KOffsetYaw);
                S = { Rad * std::cos(Yaw), Rad * std::sin(Yaw), E.OffsetHeight.At(R(KOffsetHeight)) };
            }
            for (int K = 0; K < 3; K++)
            {
                const int Keep = (E.AxisFlags >> (2 * K)) & 3;
                S[K] = Keep == 0 ? 0.0f : Keep == 1 ? std::fabs(S[K]) : Keep == 2 ? -std::fabs(S[K]) : S[K];
            }
            // v + 2 w (q x v) + 2 q x (q x v)
            const Vec Q{ E.ShapeQuat[0], E.ShapeQuat[1], E.ShapeQuat[2] };
            const Vec C1 = Cross(Q, S);
            S = Add(Add(S, Mul(C1, 2 * E.ShapeQuat[3])), Mul(Cross(Q, C1), 2));
            P.Offset = Fx.Dir(S);
        }
        else if (E.Offset == SpawnOffset::Sphere)
        {
            const float Z = 2 * R(KOffsetDir0) - 1, A = 2 * Pi * R(KOffsetDir1), Rr = std::sqrt(std::max(0.0f, 1 - Z * Z));
            P.Offset = Mul(Vec{ Rr * std::cos(A), Rr * std::sin(A), Z }, E.OffsetRadius.At(R(KOffsetRadius)));
        }
        else if (E.Offset == SpawnOffset::Cylinder)
        {
            const float Yaw = 2 * Pi * R(KOffsetYaw), Rad = E.OffsetRadius.At(R(KOffsetRadius));
            P.Offset = Add(Add(Mul(Fx.A[1], Rad * std::cos(Yaw)), Mul(Fx.A[2], Rad * std::sin(Yaw))),
                           Mul(Fx.A[0], E.OffsetHeight.At(R(KOffsetHeight))));
        }
        if (E.Relative == RunRelative::Offset && E.Offset != SpawnOffset::None)
        {
            P.Frame.O = Add(Fx.ToWorld(P.Local), P.Offset);
            P.Frame.A[0] = Normalized(P.Offset, Fx.A[0]);
            const Vec Other = std::fabs(P.Frame.A[0][2]) < 0.9f ? Vec{ 0, 0, 1 } : Vec{ 1, 0, 0 };
            P.Frame.A[1] = Normalized(Cross(Other, P.Frame.A[0]), Fx.A[1]);
            P.Frame.A[2] = Cross(P.Frame.A[0], P.Frame.A[1]);
            P.Local = {};
            P.Offset = {};
        }
        else if (E.Relative == RunRelative::World)
        {
            P.Frame.A[0] = { 1, 0, 0 }, P.Frame.A[1] = { 0, 1, 0 }, P.Frame.A[2] = { 0, 0, 1 };
        }
        return P;
    }

    // a particle's axes At msec into its life: its angles and their velocity, in its frame
    void ParticleAxes(const Element& E, const Rng& R, const Placement& P, float At, Vec Out[3])
    {
        float Ang[3];
        for (int K = 0; K < 3; K++)
            Ang[K] = E.Angles[K].At(R(KAngle0 + K)) + At * E.AngularVelocity[K].At(R(KAngVel0 + K));
        AnglesToAxis(Ang, P.Frame, Out);
    }

    // ---- forces (ForceField) and the ground, integrated

    // a field placed in the world by the effect instance holding it
    struct LiveField
    {
        const ForceField* F = nullptr;
        Vec O{}, Axis{ 1, 0, 0 };
        Orient Frame;          // a grid's box frame
        double Start = 0;      // the run's msec its life starts at
        // carried by a particle of its vector field element (ForceField::Carrier): that particle
        // (its element, random, placement, life, the run's msec it spawns at), the strength and
        // scale over its life for this effect instance
        const Element* Carrier = nullptr;
        uint32_t CSeed = 0, CElem = 0;
        int64_t CSeq = 0;
        Placement CPlace;
        float CLife = 1;
        double CSpawn = 0;
        std::vector<float> CGain, CScale;
    };

    LiveField Place(const ForceField& F, const Orient& Fx, double InstanceStart)
    {
        LiveField L;
        L.F = &F;
        const Vec Org{ F.Origin[0], F.Origin[1], F.Origin[2] }, Ax{ F.Axis[0], F.Axis[1], F.Axis[2] };
        L.O = F.World ? Add(Fx.O, Org) : Fx.ToWorld(Org);
        L.Axis = F.World ? Normalized(Ax, Vec{ 1, 0, 0 }) : Normalized(Fx.Dir(Ax), Fx.A[0]);
        L.Frame = Fx;
        L.Frame.O = L.O;
        // a game's grid: turned by its element's angles in the effect's frame (AW and after), or
        // along the world's axes (Ghosts)
        if (F.Type == ForceField::Kind::Grid && F.PerUpdate)
        {
            if (F.Turned) AnglesToAxis(F.Angles, Fx, L.Frame.A);
            else L.Frame.A[0] = { 1, 0, 0 }, L.Frame.A[1] = { 0, 1, 0 }, L.Frame.A[2] = { 0, 0, 1 };
        }
        L.Start = InstanceStart + F.StartMsec;
        return L;
    }

    float GainAt(const std::vector<float>& G, float T)
    {
        if (G.empty()) return 1;
        if (G.size() == 1) return G[0];
        const float Point = std::clamp(T, 0.0f, 1.0f) * (G.size() - 1);
        const size_t I = std::min(G.size() - 2, (size_t)Point);
        return G[I] + (G[I + 1] - G[I]) * (Point - I);
    }

    // a smooth noise of the position and time, each axis in -1..1 (three sines per axis)
    Vec Noise(const Vec& X, float Sec)
    {
        Vec N{};
        static const float W[3][3][3] = {
            { { 0.021f, 0.013f, 0.017f }, { -0.011f, 0.019f, 0.023f }, { 0.015f, -0.024f, 0.009f } },
            { { 0.018f, -0.016f, 0.012f }, { 0.025f, 0.010f, -0.014f }, { -0.013f, 0.022f, 0.019f } },
            { { 0.012f, 0.020f, -0.018f }, { -0.023f, 0.014f, 0.011f }, { 0.017f, 0.011f, 0.024f } },
        };
        for (int A = 0; A < 3; A++)
        {
            for (int K = 0; K < 3; K++)
                N[A] += std::sin(W[A][K][0] * X[0] + W[A][K][1] * X[1] + W[A][K][2] * X[2] + (1.3f + 0.7f * K + A) * Sec + 2.1f * K + A) / 3;
        }
        return N;
    }

    // what a field does at X moving at V (units/msec) Age msec into the life of a particle
    // spawned at the run's SpawnMsec: an acceleration in units/msec^2; Kill set when an
    // attractor kills it there; Drift: a field that moves the particle adds its units/msec there
    Vec FieldAt(const LiveField& L, const Vec& X, const Vec& V, float Age, float Life, double SpawnMsec, float Dt, bool& Kill, Vec* Drift = nullptr)
    {
        const ForceField& F = *L.F;
        const float T = (float)(SpawnMsec + Age - L.Start);   // the field's own time
        float Gain;
        Vec O = L.O;
        Orient Fr = L.Frame;
        float Sc = F.Scale > 0 ? F.Scale : 1.0f;
        if (L.Carrier)
        {
            // where its particle is now (the games place it there each update: iw6 0x14017e4a0),
            // turned with it (AW and after), its strength and scale at that particle's age
            const float Ca = (float)(SpawnMsec + Age - L.CSpawn);
            if (Ca < 0 || Ca > L.CLife) return {};
            const Rng Rc(L.CSeed, L.CElem, L.CSeq);
            O = PositionAt(*L.Carrier, Rc, L.CPlace, L.CLife, Ca);
            Fr.O = O;
            if (F.Type == ForceField::Kind::Grid && F.PerUpdate && F.Turned) ParticleAxes(*L.Carrier, Rc, L.CPlace, Ca, Fr.A);
            Gain = GainAt(L.CGain, Ca / L.CLife);
            if (F.Scaled && !L.CScale.empty())
            {
                const float G = GainAt(L.CScale, Ca / L.CLife);
                Sc = G > 0 ? G : 1.0f;
            }
        }
        else if (F.GainOverParticle) Gain = GainAt(F.Gain, Life > 0 ? Age / Life : 0.0f);
        else if (F.LifeMsec > 0)
        {
            if (T < 0 || T > F.LifeMsec) return {};
            Gain = GainAt(F.Gain, T / F.LifeMsec);
        }
        else Gain = GainAt(F.Gain, 0);
        const float S = F.Strength * Gain;
        if (S == 0) return {};
        const Vec D = Sub(X, O);
        const float Dist = Length(D);
        // a guessed field's reach: its radius, else a soft fall over 64 units
        const float Fall = F.Radius > 0 ? std::max(0.0f, 1 - Dist / F.Radius) : 64.0f / (64.0f + Dist);
        Vec A{};   // units/s^2 (a velocity field: units/s, the velocity it pulls to)
        using K = ForceField::Kind;
        switch (F.Type)
        {
        case K::Point:
        {
            // IW7's Attractor: forceMag / d^2 along the way to it (d^2 at least a unit here); MW2019's
            // and after: forceMag along the way, whatever the distance
            const float D2 = Dot(D, D);
            if (F.KillNear && D2 <= F.NearDistSq) Kill = true;
            if (D2 > 1e-6f) A = Mul(D, -S / (F.InverseSquare ? std::max(1.0f, D2) : 1.0f) / std::sqrt(D2));
            break;
        }
        // the vfx ForceDragGraph: velocity times (1 - S dt) each update (V in units/msec, A in units/s^2)
        // (at most all of it in one step)
        case K::Drag: A = Mul(V, -std::min(S, 1000.0f / std::max(Dt, 1e-3f)) * 1000.0f); break;
        case K::Radial: A = Mul(Normalized(D, L.Axis), S * Fall); break;
        case K::Directional: A = Mul(L.Axis, S); break;
        case K::Vortex: A = Mul(Normalized(Cross(L.Axis, D), Vec{}), S * Fall); break;
        case K::Turbulence: A = Mul(Noise(X, Age / 1000.0f), S); break;
        case K::Grid:
        {
            // the games' sampling (iw6 0x14017df10, s2 0x140162460): the point in the field's
            // frame, inside its box (times its scale), the 8 cells around it blended by where
            // it is between them (cellSize apart from min); a constant field: the first cell
            Vec Local;
            for (int I = 0; I < 3; I++) Local[I] = Dot(D, Fr.A[I]);
            float C[3];
            int I0[3];
            for (int I = 0; I < 3; I++)
            {
                const float Lo = F.Min[I] * Sc, Ext = (F.Max[I] - F.Min[I]) * Sc;
                if (F.Dims[I] <= 0 || Ext < 0) return {};
                if (Local[I] < Lo || Local[I] > Lo + Ext) return {};
                const float Step = F.Cell[I] > 0 ? F.Cell[I] * Sc : F.Dims[I] > 1 ? Ext / (F.Dims[I] - 1) : 1.0f;
                const float U = Step > 0 ? (Local[I] - Lo) / Step : 0.0f;
                I0[I] = std::clamp((int)U, 0, std::max(0, F.Dims[I] - 2));
                C[I] = F.Dims[I] > 1 ? std::clamp(U - I0[I], 0.0f, 1.0f) : 0.0f;
            }
            if (F.Constant)
            {
                A = Mul(Fr.Dir(Vec{ F.Vectors[0], F.Vectors[1], F.Vectors[2] }), S);
                break;
            }
            Vec Sum{};
            for (int Corner = 0; Corner < 8; Corner++)
            {
                float W = 1;
                size_t Cell = 0, Mul_ = 1;
                for (int I = 0; I < 3; I++)
                {
                    const int B = (Corner >> I) & 1;
                    const int Idx = std::min(F.Dims[I] - 1, I0[I] + B);
                    W *= B ? C[I] : 1 - C[I];
                    Cell += (size_t)Idx * Mul_;
                    Mul_ *= (size_t)F.Dims[I];
                }
                for (int I = 0; I < 3; I++) Sum[I] += W * F.Vectors[Cell * 3 + I];
            }
            A = Mul(Fr.Dir(Sum), S);
            break;
        }
        }
        // a game's field: a velocity field sets the velocity (the step ends at its velocity), a
        // force adds its vector to the velocity each update (60 a second here: the games do it
        // each client frame, whatever its length)
        if (F.Moves)
        {
            if (Drift) *Drift = Add(*Drift, Mul(A, 1.0f / 1000.0f));
            return {};
        }
        if (F.PerUpdate)
        {
            if (F.Velocity) return Mul(Sub(Mul(A, 1.0f / 1000.0f), V), 1.0f / std::max(1.0f, Dt));
            return Mul(A, 60.0f / 1e6f);
        }
        // a velocity field pulls the velocity to its own over a quarter second
        if (F.Velocity) return Mul(Sub(Mul(A, 1.0f / 1000.0f), V), 4.0f / 1000.0f);
        return Mul(A, 1.0f / 1e6f);
    }

    // where an integrated particle is Age msec into its Life, and how it goes
    struct Motion
    {
        Vec Pos{}, Vel{};      // units, units/msec
        bool Dead = false;     // killed (on the ground, by an attractor)
        bool Hit = false;      // touched the ground, at HitAge, HitPos
        float HitAge = 0;
        Vec HitPos{};
    };

    Motion Integrate(const Element& E, const Rng& R, const Placement& P, float Life, float Age, double SpawnMsec, float Ground,
                     const std::vector<LiveField>& Fields, const SimOptions& O)
    {
        Motion M;
        Age = std::clamp(Age, 0.0f, Life);
        const int Steps = std::clamp((int)std::ceil(Age / std::max(1.0f, O.StepMsec)), 1, std::max(1, O.MaxSteps));
        const float Dt = Age / Steps;
        const float Bounce = E.Bounce.At(R(KElastic));
        Vec B0 = PositionAt(E, R, P, Life, 0), D{}, U{};   // the closed-form path, what forces added to it
        Vec X = B0;
        bool Resting = false;
        for (int S = 0; S < Steps && Dt > 0; S++)
        {
            const float T1 = Dt * (S + 1);
            const Vec B1 = PositionAt(E, R, P, Life, T1);
            const Vec Bv = Mul(Sub(B1, B0), 1.0f / Dt);
            B0 = B1;
            if (Resting) continue;
            const Vec V = Add(Bv, U);
            Vec A{}, Drift{};
            bool Kill = false;
            for (const LiveField& L : Fields) A = Add(A, FieldAt(L, X, V, T1 - Dt, Life, SpawnMsec, Dt, Kill, &Drift));
            if (Kill)
            {
                M.Dead = true;
                break;
            }
            U = Add(U, Mul(A, Dt));
            D = Add(D, Mul(Add(U, Drift), Dt));
            X = Add(B1, D);
            M.Vel = Add(Bv, U);
            if (!E.Collide || X[2] >= Ground || M.Vel[2] >= 0) continue;
            // the ground: reflected and slowed (IW7's ray cast keeps bounce of the speed), killed, or stopped
            if (!M.Hit)
            {
                M.Hit = true;
                M.HitAge = T1;
                M.HitPos = { X[0], X[1], Ground };
            }
            D[2] += Ground - X[2];
            X[2] = Ground;
            if (E.DieOnTouch)
            {
                M.Dead = true;
                break;
            }
            const Vec After = { M.Vel[0] * Bounce, M.Vel[1] * Bounce, -M.Vel[2] * Bounce };
            // slower than 20 units/s: at rest where it is
            if (Bounce <= 0 || Length(After) < 0.02f)
            {
                Resting = true;
                M.Vel = {};
                continue;
            }
            U = Sub(After, Bv);
            M.Vel = After;
        }
        M.Pos = X;
        return M;
    }
}

struct Simulator::Fields
{
    std::vector<LiveField> List;
};

Simulator::Simulator(std::shared_ptr<Library> L, std::shared_ptr<const Effect> Root) : Lib(std::move(L)), RootFx(std::move(Root)) {}

const Effect* Simulator::Child(const std::string& Name)
{
    if (Name.empty() || !Lib) return nullptr;
    auto Fx = Lib->ByName(Name);
    if (!Fx) return nullptr;
    if (std::find(Keep.begin(), Keep.end(), Fx) == Keep.end()) Keep.push_back(Fx);
    return Fx.get();
}

double Simulator::Span(const Effect* Fx, int Depth)
{
    if (!Fx || Depth > Opt.MaxDepth) return 0;
    if (const auto It = Spans.find(Fx); It != Spans.end()) return It->second;
    Spans[Fx] = 0;   // an effect that starts itself stops here
    double Most = 0;
    for (const auto& E : Fx->Elements)
    {
        // a sound's or a decal's life draws nothing here
        if (E.Type == ElemType::Sound || E.Type == ElemType::Decal || E.Type == ElemType::Other || E.Type == ElemType::VectorField ||
            E.UnderwaterOnly)
            continue;
        double D = MaxOf(E.DelayMsec) + MaxOf(E.LifeMsec);
        if (E.Group == SpawnGroup::Looping)
        {
            const double Loop = Fx->LoopingLifeMsec > 0 && Fx->LoopingLifeMsec < INT_MAX ? Fx->LoopingLifeMsec : Opt.ChildLoopMsec;
            D += Loop;
        }
        double Children = 0;
        for (const auto& N : E.Effects) Children = std::max(Children, Span(Child(N), Depth + 1));
        for (const std::string* N : { &E.OnDeath, &E.Emitted, &E.Attached })
            Children = std::max(Children, Span(Child(*N), Depth + 1));
        if (E.Collide) Children = std::max(Children, Span(Child(E.OnImpact), Depth + 1));
        Most = std::max(Most, D + Children);
    }
    Spans[Fx] = Most;
    return Most;
}

float Simulator::GroundZ() const
{
    const Effect& Fx = *RootFx;
    const bool Standing = Fx.BoundsKnown && Fx.BoundsCenter[2] >= Fx.BoundsHalf[2] * 0.5f;
    return Opt.ForwardUp || Standing ? 0.0f : -Opt.GroundBelow;
}

double Simulator::DurationMsec()
{
    const Effect& Fx = *RootFx;
    double D = Span(&Fx, 0);
    if (Fx.Loops())
    {
        double Life = 0;
        for (const auto& E : Fx.Elements) Life = std::max(Life, (double)MaxOf(E.LifeMsec));
        if (Fx.LoopingLifeMsec > 0 && Fx.LoopingLifeMsec < INT_MAX) D = std::max(D, Fx.LoopingLifeMsec + Life);
        else D = std::max(1000.0, Life * 2);
    }
    return std::max(D, 100.0);
}

void Simulator::Evaluate(double Msec, Frame& Out)
{
    if (Cached && CachedMsec == Msec)
    {
        Out = Last;
        return;
    }
    Out = Frame{};
    Instance Root;
    Root.Fx = RootFx.get();
    Root.Seed = Opt.Seed;
    if (Opt.ForwardUp)
    {
        // forward (X) up, left kept: X->Z, Z->-X
        Root.Axis[0][0] = 0, Root.Axis[0][1] = 0, Root.Axis[0][2] = 1;
        Root.Axis[2][0] = -1, Root.Axis[2][1] = 0, Root.Axis[2][2] = 0;
    }
    if (RootFx->LoopingLifeMsec > 0 && RootFx->LoopingLifeMsec < INT_MAX) Root.LoopStopMsec = RootFx->LoopingLifeMsec;
    Run(Root, Msec, Out);
    Last = Out;
    CachedMsec = Msec;
    Cached = true;
}

void Simulator::Run(const Instance& I, double Now, Frame& Out)
{
    const double T = Now - I.StartMsec;
    if (T < 0 || !I.Fx) return;
    // effects started by effects: at most MaxEffects a frame (an emitter every half unit of
    // every debris' path started thousands)
    if (Out.Effects >= Opt.MaxEffects)
    {
        Out.Capped = true;
        return;
    }
    const float Ground = GroundZ();
    Out.Effects++;
    Orient Fx;
    Fx.O = { I.Origin[0], I.Origin[1], I.Origin[2] };
    for (int K = 0; K < 3; K++) Fx.A[K] = { I.Axis[K][0], I.Axis[K][1], I.Axis[K][2] };
    // its vector fields join those placed by the effects that started it: they move the
    // particles of this effect and of those it starts that use vector fields (the games' fields
    // act on every such particle around)
    std::shared_ptr<const Fields> Placed = I.Placed;
    if (!I.Fx->Fields.empty())
    {
        auto All = std::make_shared<Fields>();
        if (I.Placed) All->List = I.Placed->List;
        for (const ForceField& F : I.Fx->Fields)
        {
            const Element* C = F.Carrier >= 0 && F.Carrier < (int)I.Fx->Elements.size() ? &I.Fx->Elements[F.Carrier] : nullptr;
            if (!C || C->Type != ElemType::VectorField)
            {
                All->List.push_back(Place(F, Fx, I.StartMsec));
                continue;
            }
            // one field at each particle of its element alive since the oldest particle that may
            // still draw spawned (the games' pool: 256 fields), its strength lerp(base, amplitude,
            // r) and its scale base + r2 * amplitude over that particle's life, r and r2 the
            // effect instance's (iw6 0x1402f7180: the effect's random index; s2 0x14051f310)
            double Longest = 0;
            for (const Element& E : I.Fx->Elements) Longest = std::max(Longest, (double)MaxOf(E.LifeMsec) + std::max(0.0f, MaxOf(E.DelayMsec)));
            const double Window = MaxOf(C->LifeMsec) + Longest + Opt.ChildLoopMsec;
            std::vector<Spawn> Carriers = SpawnsOf(*C, (uint32_t)F.Carrier, I.Seed, T, Window, I.LoopStopMsec);
            if (Carriers.size() > 64) Carriers.erase(Carriers.begin(), Carriers.end() - 64);
            const Rng Re(I.Seed, 0xffffffffu, -3);
            const float Rs = Re(KColor), Rs2 = Re(KScale);
            std::vector<float> Gain, Scale;
            for (size_t K = 0; K < F.GainBase.size(); K++) Gain.push_back(F.GainBase[K] * (1 - Rs) + F.GainAmp[K] * Rs);
            for (size_t K = 0; K < F.ScaleBase.size(); K++) Scale.push_back(F.ScaleBase[K] + Rs2 * F.ScaleAmp[K]);
            if (Gain.empty()) Gain = F.Gain;
            for (const Spawn& Sp : Carriers)
            {
                const Rng R(I.Seed, (uint32_t)F.Carrier, Sp.Seq);
                LiveField L = Place(F, Fx, I.StartMsec);
                L.Carrier = C;
                L.CSeed = I.Seed, L.CElem = (uint32_t)F.Carrier, L.CSeq = Sp.Seq;
                L.CPlace = PlaceParticle(*C, R, Fx);
                L.CLife = std::max(1.0f, RangeInt(C->LifeMsec, R(KLife)));
                L.CSpawn = I.StartMsec + Sp.At;
                L.CGain = Gain;
                L.CScale = Scale;
                All->List.push_back(std::move(L));
            }
        }
        Placed = std::move(All);
    }

    for (uint32_t Ei = 0; Ei < (uint32_t)I.Fx->Elements.size(); Ei++)
    {
        const Element& E = I.Fx->Elements[Ei];
        // a type the preview does not know (a vfx id the layout does not name): nothing drawn; a
        // vector field: its effect's Fields
        if (E.Type == ElemType::Sound || E.Type == ElemType::Other || E.Type == ElemType::VectorField || E.UnderwaterOnly) continue;
        const float MaxLife = std::max(1.0f, MaxOf(E.LifeMsec)), MaxDelay = std::max(0.0f, MaxOf(E.DelayMsec));
        // what this element's particles start, and how long that may still draw
        const Effect* Runner = nullptr;
        const Effect* OnDeath = nullptr;
        const Effect* Emitted = nullptr;
        const Effect* OnImpact = nullptr;
        const bool Deeper = I.Depth < Opt.MaxDepth;
        double ChildSpan = 0;
        if (Deeper)
        {
            if ((E.Type == ElemType::Runner || !E.Effects.empty()) && !E.Effects.empty()) Runner = Child(E.Effects[0]);
            if (!Runner && !E.Attached.empty()) Runner = Child(E.Attached);
            OnDeath = Child(E.OnDeath);
            Emitted = Child(E.Emitted);
            if (E.Collide) OnImpact = Child(E.OnImpact);
            for (const Effect* C : { Runner, OnDeath, Emitted, OnImpact }) ChildSpan = std::max(ChildSpan, Span(C, I.Depth + 1));
        }
        const double Window = MaxLife + MaxDelay + ChildSpan;
        // the forces on its particles, placed with this instance: then they are integrated, as
        // are those that bounce or start an effect where they hit the ground
        std::vector<LiveField> Live;
        for (const ForceField& F : E.Fields) Live.push_back(Place(F, Fx, I.StartMsec));
        if (E.UseEffectFields && Placed) Live.insert(Live.end(), Placed->List.begin(), Placed->List.end());
        const bool Dynamic = !Live.empty() || (E.Collide && (MaxOf(E.Bounce) > 0 || OnImpact));

        // the spawns that may matter now
        const std::vector<Spawn> Spawns = SpawnsOf(E, Ei, I.Seed, T, Window, I.LoopStopMsec);

        TrailStrip Ribbon;                 // a trail element's particles joined
        // or each one's own path, made only when the ribbon has no length: its particles' spawns
        struct Pending { int64_t Seq; Placement P; float Life; double Age; };
        std::vector<Pending> Paths;
        // a trail spawning every msec (smoke tendrils: 1500 alive) joins at most MaxTrailPoints
        // of its particles, every Nth: its ribbon's shape, a hundredth of the work
        const size_t Every = E.Type == ElemType::Trail ? std::max<size_t>(1, (Spawns.size() + Opt.MaxTrailPoints - 1) / Opt.MaxTrailPoints) : 1;
        for (size_t Si = 0; Si < Spawns.size(); Si++)
        {
            const Spawn& S = Spawns[Si];
            if (Every > 1 && Si % Every != 0 && Si + 1 != Spawns.size()) continue;
            if (Out.Particles.size() + Out.Trails.size() + Paths.size() >= Opt.MaxParticles)
            {
                Out.Capped = true;
                return;
            }
            const double Age = T - S.At;
            if (Age < 0) continue;
            const Rng R(I.Seed, Ei, S.Seq);
            const float Life = std::max(1.0f, RangeInt(E.LifeMsec, R(KLife)));
            if (Age > Life + ChildSpan) continue;

            // its frame: the effect's, or for "offset" the spawn offset's direction
            const Placement P = PlaceParticle(E, R, Fx);
            const auto Axes = [&](float At, Vec Out3[3]) { ParticleAxes(E, R, P, At, Out3); };

            // the effects it starts
            if (Runner && S.At <= T)
            {
                Instance C;
                C.Fx = Runner;
                C.StartMsec = I.StartMsec + S.At;
                C.LoopStopMsec = Life;
                const Vec O = PositionAt(E, R, P, Life, 0);
                Vec Ax[3];
                Axes(0, Ax);
                for (int K = 0; K < 3; K++)
                {
                    C.Origin[K] = O[K];
                    for (int L = 0; L < 3; L++) C.Axis[K][L] = Ax[K][L];
                }
                C.Seed = R.Bits(KChildSeed);
                C.Depth = I.Depth + 1;
                C.Placed = Placed;
                Run(C, Now, Out);
            }
            if (OnDeath && Age >= Life)
            {
                Instance C;
                C.Fx = OnDeath;
                C.StartMsec = I.StartMsec + S.At + Life;
                C.LoopStopMsec = OnDeath->LoopingLifeMsec > 0 && OnDeath->LoopingLifeMsec < INT_MAX ? OnDeath->LoopingLifeMsec : Opt.ChildLoopMsec;
                const Vec O = PositionAt(E, R, P, Life, Life);
                for (int K = 0; K < 3; K++)
                {
                    C.Origin[K] = O[K];
                    for (int L = 0; L < 3; L++) C.Axis[K][L] = I.Axis[K][L];
                }
                C.Seed = R.Bits(KChildSeed + 1);
                C.Depth = I.Depth + 1;
                C.Placed = Placed;
                Run(C, Now, Out);
            }
            if (Emitted)
            {
                // one every emitDist units along its path so far
                const float Every = std::max(0.5f, E.EmitDist.At(R(KEmit)));
                const int Steps = 32;
                const float Until = (float)std::min<double>(Age, Life);
                Vec Prev = PositionAt(E, R, P, Life, 0);
                float Walked = 0, Next = Every;
                int Emits = 0;
                for (int K = 1; K <= Steps && Emits < 64; K++)
                {
                    const float At = Until * K / Steps;
                    const Vec Pos = PositionAt(E, R, P, Life, At);
                    const float Seg = Length(Sub(Pos, Prev));
                    while (Seg > 0 && Walked + Seg >= Next && Emits < 64)
                    {
                        const float F = (Next - Walked) / Seg;
                        const Vec O = Add(Prev, Mul(Sub(Pos, Prev), F));
                        Instance C;
                        C.Fx = Emitted;
                        C.StartMsec = I.StartMsec + S.At + Until * (K - 1 + F) / Steps;
                        C.LoopStopMsec = Opt.ChildLoopMsec;
                        for (int X = 0; X < 3; X++)
                        {
                            C.Origin[X] = O[X];
                            for (int L = 0; L < 3; L++) C.Axis[X][L] = I.Axis[X][L];
                        }
                        C.Seed = R.Bits(KChildSeed + 2 + Emits);
                        C.Depth = I.Depth + 1;
                        C.Placed = Placed;
                        if (Now - C.StartMsec < Span(Emitted, I.Depth + 1)) Run(C, Now, Out);
                        Next += Every + E.EmitDistVariance.At(R.Bits(KEmit + Emits) * (1.0f / 4294967296.0f));
                        Emits++;
                    }
                    Walked += Seg;
                    Prev = Pos;
                }
            }

            // integrated: where forces and the ground took it, the effect it starts where it hit
            Motion Mo;
            if (Dynamic && (Age < Life || OnImpact) && E.Type != ElemType::Runner && !E.Fountain)
            {
                Mo = Integrate(E, R, P, Life, (float)std::min<double>(Age, Life), I.StartMsec + S.At, Ground, Live, Opt);
                if (OnImpact && Mo.Hit)
                {
                    Instance C;
                    C.Fx = OnImpact;
                    C.StartMsec = I.StartMsec + S.At + Mo.HitAge;
                    C.LoopStopMsec = OnImpact->LoopingLifeMsec > 0 && OnImpact->LoopingLifeMsec < INT_MAX ? OnImpact->LoopingLifeMsec : Opt.ChildLoopMsec;
                    for (int K = 0; K < 3; K++)
                    {
                        C.Origin[K] = Mo.HitPos[K];
                        // its forward the ground's normal (up), as an impact's
                        C.Axis[0][K] = K == 2 ? 1.0f : 0.0f;
                        C.Axis[1][K] = K == 1 ? 1.0f : 0.0f;
                        C.Axis[2][K] = K == 0 ? -1.0f : 0.0f;
                    }
                    C.Seed = R.Bits(KChildSeed + 3);
                    C.Depth = I.Depth + 1;
                    C.Placed = Placed;
                    Run(C, Now, Out);
                }
            }

            // the particle itself, while it lives
            if (Age >= Life || E.Type == ElemType::Runner || Mo.Dead) continue;
            if (E.Type == ElemType::CameraShake)
            {
                // CoD2's: no picture, the camera shaken by its size graph
                Particle Q;
                VisualAt(E, R, Life, (float)Age, Q);
                if (std::isfinite(Q.Size[0])) Out.Shake += std::clamp(Q.Size[0], 0.0f, 4.0f);
                continue;
            }
            if (E.Fountain)
            {
                if (!Sparks(E, R, I.Seed, Ei, S.Seq, P, Life, (float)Age, Ground, Opt.MaxParticles, Out))
                {
                    Out.Capped = true;
                    return;
                }
                continue;
            }
            Particle Pt;
            Pt.El = &E;
            Pt.Type = E.Type;
            Pt.Seed = R.Bits(KChildSeed + 100);
            if (!E.Materials.empty()) Pt.Mat = &E.Materials[std::min<size_t>(E.Materials.size() - 1, (size_t)(R(KMaterial) * E.Materials.size()))];
            if (!E.Models.empty()) Pt.Model = &E.Models[std::min<size_t>(E.Models.size() - 1, (size_t)(R(KModel) * E.Models.size()))];
            Vec Pos, Dir;
            if (Dynamic)
            {
                Pos = Mo.Pos;
                Dir = Normalized(Mo.Vel, Vec{});
                if (Length(Dir) == 0) Dir = Normalized(Sub(PositionAt(E, R, P, Life, (float)std::min<double>(Life, Age + 4.0)), Pos), P.Frame.A[0]);
            }
            else
            {
                Pos = PositionAt(E, R, P, Life, (float)Age);
                if (E.Collide && Pos[2] < Ground)
                {
                    if (E.DieOnTouch) continue;
                    Pos[2] = Ground;
                }
                const Vec Before = PositionAt(E, R, P, Life, (float)std::max(0.0, Age - 4.0));
                Dir = Normalized(Sub(Pos, Before), Vec{});
                if (Length(Dir) == 0)
                {
                    const Vec After = PositionAt(E, R, P, Life, (float)std::min<double>(Life, Age + 4.0));
                    Dir = Normalized(Sub(After, Pos), P.Frame.A[0]);
                }
            }
            for (int K = 0; K < 3; K++)
            {
                Pt.Pos[K] = Pos[K];
                Pt.Dir[K] = Dir[K];
            }
            Vec Ax[3];
            Axes((float)Age, Ax);
            for (int K = 0; K < 3; K++)
                for (int L = 0; L < 3; L++) Pt.Axis[K][L] = Ax[K][L];
            VisualAt(E, R, Life, (float)Age, Pt);
            AtlasAt(E, R, S.Seq, Life, (float)Age, Pt.Uv);
            // an effect whose numbers overflow (an odd file): nothing drawn for it, nothing sorted on a NaN
            if (!Finite(Pt.Pos, 3) || !Finite(Pt.Size, 2) || !Finite(&Pt.Scale, 1) || !std::isfinite(Pt.Rotation)) continue;
            if (E.Type == ElemType::Trail)
            {
                // a point of the element's ribbon (its particles in spawn order, as the games
                // join them), and its own path over the last part of its life for when the
                // ribbon has no length (an effect that does not move)
                TrailStrip::Point Tp{};
                std::copy(Pt.Pos, Pt.Pos + 3, Tp.Pos);
                Tp.Width = Pt.Size[0];
                std::copy(Pt.Color, Pt.Color + 4, Tp.Color);
                if (Ribbon.Points.empty())
                {
                    Ribbon.Mat = Pt.Mat;
                    std::copy(Pt.Uv, Pt.Uv + 4, Ribbon.Uv);
                }
                Ribbon.Points.push_back(Tp);
                Paths.push_back({ S.Seq, P, Life, Age });
                continue;
            }
            if (E.Sim)
            {
                // a baked particle sim, as the games draw it (iw6 0x1402cc020 decoding with
                // 0x1402cd050; s1 0x28d2e0/0x28e670, h1 0x3b51b0/0x3b6530, s2 0x4ed190/0x4ee570):
                // while the particle is younger than the sim's duration (nothing after it, the last frame
                // under holdLastFrame), frame floor(age s * playbackRate), each record lerped to its next-frame values by the
                // fraction; a sim particle at min + u16/65535 * boundsDelta from the particle, in
                // its effect's frame (not the particle's angles); half extents u16/65535 * maxWidth
                // (maxHeight) times the element's size; turned by the element's rotation +
                // 2 pi u16/65535 + pi s16/32767 * fraction; its lifetime t = u16/65535 * duration +
                // fraction / (duration * rate) is the element's normalized time for its atlas and,
                // evalVisStatePerParticle, for its visual state, evaluated with the random of its
                // particle id; the colour table tints the element's colour (AW and after)
                const ParticleSimData& Sd = *E.Sim;
                const double Sec = Age / 1000.0;
                const bool Over = !(Sec < Sd.Duration);
                if (Over && !Sd.HoldLastFrame) continue;
                const double At = Over ? (double)Sd.Frames.size() - 1 : Sec * Sd.Rate;
                const float Scale = Sd.Scale.Base + Sd.Scale.Amp * R(KSimScale);
                const size_t Fi = (size_t)std::max(0.0, std::floor(At));
                if (Fi >= Sd.Frames.size()) continue;
                const float Fr = (float)std::clamp(At - Fi, 0.0, 1.0);
                const auto [First, Count] = Sd.Frames[Fi];
                const auto U = [](uint16_t V) { return V / 65535.0f; };
                const auto Lerp16 = [&](const uint16_t* Q, int K) { return ((float)Q[8 + K] - (float)Q[K]) * Fr + (float)Q[K]; };
                for (uint32_t J = 0; J < Count; J++)
                {
                    if (Out.Particles.size() >= Opt.MaxParticles)
                    {
                        Out.Capped = true;
                        return;
                    }
                    const uint16_t* Q = &Sd.Particles[(size_t)(First + J) * 16];
                    Particle Sp = Pt;
                    // its own random (the games: particle id * 0x277f + the effect's and the
                    // element's seeds): the same id gets the same one in every frame
                    const Rng Rp(I.Seed, Ei, -2 - (int64_t)Q[7]);
                    const float Tn = Fr / std::max(1e-6f, Sd.Duration * Sd.Rate) + U(Q[6]) * Sd.Duration;
                    if (Sd.PerParticle) VisualAt(E, Rp, Life, std::clamp(Tn, 0.0f, 1.0f) * Life, Sp);
                    if (const int Cells = E.AtlasCols * E.AtlasRows; Cells > 1 && !Sd.Cells.empty())
                        AtlasCell(E, Sd.Cells[(size_t)(First + J) * 2 + (Fr >= 0.5f ? 1 : 0)] % Cells, Sp.Uv);
                    else
                        AtlasAt(E, Rp, S.Seq, Life, std::clamp(Tn, 0.0f, 1.0f) * Life, Sp.Uv);
                    Vec L;
                    for (int K = 0; K < 3; K++) L[K] = (Lerp16(Q, K) / 65535.0f * Sd.Delta[K] + Sd.Min[K]) * Scale;
                    const Vec W = Add(Pos, P.Frame.Dir(L));
                    for (int K = 0; K < 3; K++) Sp.Pos[K] = W[K];
                    Sp.Size[0] *= Lerp16(Q, 3) / 65535.0f * Sd.MaxWidth;
                    Sp.Size[1] *= Lerp16(Q, 4) / 65535.0f * Sd.MaxHeight;
                    Sp.Rotation += 2 * Pi * U(Q[5]) + Pi * ((int16_t)Q[13] / 32767.0f) * Fr;
                    if (Sd.TableColor && !Sd.Colors.empty())
                    {
                        const auto& C0 = Sd.Colors[std::min<size_t>(Q[14], Sd.Colors.size() - 1)];
                        const auto& C1 = Sd.Colors[std::min<size_t>(Q[15], Sd.Colors.size() - 1)];
                        for (int K = 0; K < 4; K++) Sp.Color[K] *= std::clamp(C0[K] + (C1[K] - C0[K]) * Fr, 0.0f, 1.0f);
                    }
                    Sp.Seed = Pt.Seed + J;
                    Out.Particles.push_back(Sp);
                }
                continue;
            }
            Out.Particles.push_back(Pt);
        }
        if (E.Type == ElemType::Trail)
        {
            float Length_ = 0;
            for (size_t K = 1; K < Ribbon.Points.size(); K++)
            {
                const auto& A = Ribbon.Points[K - 1].Pos;
                const auto& B = Ribbon.Points[K].Pos;
                Length_ += Length(Vec{ B[0] - A[0], B[1] - A[1], B[2] - A[2] });
            }
            if (Ribbon.Points.size() >= 2 && Length_ > 1.0f)
            {
                TrailTexture(E, T, Ribbon);
                Out.Trails.push_back(std::move(Ribbon));
            }
            else
                for (const Pending& Pe : Paths)
                {
                    const Rng R(I.Seed, Ei, Pe.Seq);
                    TrailStrip Own;
                    AtlasAt(E, R, Pe.Seq, Pe.Life, (float)Pe.Age, Own.Uv);
                    if (!E.Materials.empty())
                        Own.Mat = &E.Materials[std::min<size_t>(E.Materials.size() - 1, (size_t)(R(KMaterial) * E.Materials.size()))];
                    const float Span_ = E.TrailLength > 0 ? E.TrailLength : Pe.Life * 0.5f;
                    const float From = (float)std::max(0.0, Pe.Age - Span_);
                    const int Points = 16;
                    for (int K = 0; K <= Points; K++)
                    {
                        const float At = From + ((float)Pe.Age - From) * K / Points;
                        Particle Q;
                        VisualAt(E, R, Pe.Life, At, Q);
                        const Vec Q3 = PositionAt(E, R, Pe.P, Pe.Life, At);
                        TrailStrip::Point Op{};
                        for (int X = 0; X < 3; X++) Op.Pos[X] = Q3[X];
                        Op.Width = Q.Size[0];
                        std::copy(Q.Color, Q.Color + 4, Op.Color);
                        Op.V = (float)K / Points;
                        if (Finite(Op.Pos, 3) && Finite(&Op.Width, 1)) Own.Points.push_back(Op);
                    }
                    TrailTexture(E, T, Own);
                    Out.Trails.push_back(std::move(Own));
                }
        }
    }
}
}
