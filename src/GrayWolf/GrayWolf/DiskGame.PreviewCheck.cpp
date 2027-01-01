#include "stdafx.h"

// zone-preview-check <zone> --game <id>: whether each kind the install index lists of a zone is one a
// preview takes alone. The zone is listed as the index lists it (WeighAll), then a few assets of each kind are
// asked one at a time, as a preview asks them: a kind read whole is a failure, unless it is one of Accepted.
// A kind listed and not resumed gives the same files, a hundred times slower, and nothing else tells.

#include "DiskGame.h"
#include "DiskGameCli.h"

#include "CliOptions.h"
#include "CliSupport.h"
#include "ExportNaming.h"
#include "GameCommand.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <map>
#include <string>
#include <vector>

namespace DiskGame
{
namespace
{
    // the kinds of a game read whole on purpose, and why; Name: that asset alone
    struct Accepted
    {
        const char* Game;
        Kind K;
        const char* Name;
        const char* Why;
    };
    constexpr const char* NotCompared = "its partial open is for sounds alone: the other kinds were not compared through one";
    constexpr Accepted AcceptedWhole[] = {
        { "vanguard", Kind::Model, nullptr, NotCompared },
        { "vanguard", Kind::Anim, nullptr, NotCompared },
        { "vanguard", Kind::Image, nullptr, NotCompared },
        { "vanguard", Kind::Material, nullptr, NotCompared },
        { "vanguard", Kind::Fx, nullptr, NotCompared },
        { "vanguard", Kind::Camo, nullptr, NotCompared },
        { "vanguard", Kind::Video, nullptr, NotCompared },
        { "bo4", Kind::Image, "vdreveal", "it reaches most of its zone (22 331 assets of zm_escape, over the limit)" },
        { "coldwar", Kind::Camo, nullptr, "its index lists a camo without where it is" },
    };

    const Accepted* AcceptedFor(const IDiskGame& Game, Kind K, const std::string* Name)
    {
        for (const Accepted& A : AcceptedWhole)
            if (A.K == K && std::strcmp(A.Game, Game.Id()) == 0 && (Name ? A.Name && *Name == A.Name : A.Name == nullptr)) return &A;
        return nullptr;
    }

    // Asked opened alone: whether the zone was not read whole for it, why when it was
    bool Alone(const IDiskGame& Game, const std::string& Path, const ExportOptions& O, const AssetId& Asked, int Tries, std::string& Why, double& Seconds)
    {
        const auto Only = std::make_shared<const Selection>(Selection{ Asked });
        // (twice: a resume index from before the kind was listed is written again by the first)
        for (int Try = 0; Try < Tries; Try++)
        {
            const PartialScope Partial(Only);
            const auto Start = std::chrono::steady_clock::now();
            std::string Error;
            const auto Zone = Game.Open(Path, O, Error);
            Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
            if (!Zone)
            {
                Why = "did not open: " + Error;
                return false;
            }
            if (Zone->OpenedPartially() || Zone->ReadWholeAsQuick()) return true;
            Why = Zone->ReadWholeWhy();
            if (Why.empty()) Why = "read whole, no reason told";
        }
        return false;
    }

    int RunPreviewCheck(const CliOptions& Options, const std::string& Input)
    {
        const auto Fail = [&](const std::string& Why) {
            CliReport(Options, "result=error\nreason=" + Why + "\n");
            return 1;
        };
        const IDiskGame* Game = Options.DiskGameId.empty() ? Detect(Input) : Find(Options.DiskGameId);
        if (Game == nullptr) return Fail("no disk reader for " + Input);
        ExportOptions O;
        O.Install = Options.Install;
        O.Cache = Options.Cache;
        std::vector<std::string> Zones;
        std::string Error;
        if (!Game->Zones(Input, O, Zones, Error))
        {
            std::string Why;
            Zones.clear();
            if (O.Install.empty() || !Game->ResolveZones(O.Install, { Input }, O, Zones, Why)) return Fail(Error);
        }
        if (Zones.empty()) return Fail("no zone in " + Input);
        const std::string& Path = Zones.front();
        const IDiskGame& Its = Game->GameOfZone(Path);

        std::map<Kind, std::vector<std::string>> Listed;
        std::map<Kind, std::vector<std::string>> Missed;   // listed, not in the resume index
        double Whole = 0;
        {
            const auto Start = std::chrono::steady_clock::now();
            const auto Zone = Its.Open(Path, O, Error);
            if (!Zone) return Fail("the zone did not open: " + Error);
            Whole = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
            std::vector<std::pair<AssetId, Weight>> Index;
            WeighAll(*Zone, Index);
            for (auto& A : Zone->NotAlone(Index)) Missed[A.K].push_back(std::move(A.Name));
            for (auto& [A, W] : Index) Listed[A.K].push_back(std::move(A.Name));
        }
        const size_t Each = Options.Limit ? Options.Limit : 2;
        size_t Bad = 0;
        std::string Lines;
        for (auto& [K, Names] : Listed)
        {
            size_t Alones = 0, Asked = 0;
            const Accepted* Known = AcceptedFor(Its, K, nullptr);
            const size_t Sampled = std::min(Known ? 1 : Each, Names.size());   // (one whole read tells)
            double Slowest = 0;
            std::string Why, Example;
            for (size_t N = 0; N < Sampled; N++)
            {
                const AssetId A{ K, Names[N * (Names.size() - 1) / (std::max<size_t>(2, Sampled) - 1)] };
                if (AcceptedFor(Its, K, &A.Name)) continue;
                double Seconds = 0;
                std::string Told;
                Asked++;
                if (Alone(Its, Path, O, A, Known ? 1 : 2, Told, Seconds)) Alones++;
                else if (Example.empty()) Example = A.Name, Why = Told;
                Slowest = std::max(Slowest, Seconds);
            }
            const bool Ok = Known ? Alones < Asked : Alones == Asked;   // (an exception no longer one is told too)
            Bad += !Ok;
            if (const auto& M = Missed[K]; !M.empty()) Example += std::format("{}{} of the listed not in the resume index, as {}", Example.empty() ? "" : "; ", M.size(), M.front());
            Lines += std::format("{}={}\tlisted {}\talone {} of {}\t{:.2f} s{}{}\n", KindName(K),
                                 Ok ? Known ? "accepted" : "ok" : Known ? "no_longer_an_exception" : "READ_WHOLE", Names.size(), Alones, Asked, Slowest,
                                 Example.empty() ? std::string() : "\t" + Example + ": " + Why, Known ? std::string("\taccepted: ") + Known->Why : std::string());
        }
        CliReport(Options, std::string(Bad ? "result=mismatch" : "result=ok") + "\ngame=" + Its.Id() + "\nzone=" + Path + std::format("\nwhole_seconds={:.2f}\n", Whole) +
                               "kinds=" + std::to_string(Listed.size()) + "\nkinds_read_whole=" + std::to_string(Bad) + "\n" + Lines);
        return Bad ? 2 : 0;
    }

    void AddPreviewCheckOptions(CLI::App& Sub, CliOptions& Options)
    {
        Sub.add_option("--game", Options.DiskGameId, "The game; detected from the zone when omitted");
    }

    const GameCommand PreviewCheckCommand{
        "zone-preview-check",
        "Whether an asset of each kind the install index lists of a zone is read alone, as a preview asks it, not with its whole zone "
        "(--limit: how many of each kind, 2 by default)",
        "A zone",
        RunPreviewCheck,
        AddPreviewCheckOptions,
    };
    const GameCommandRegistration PreviewCheckRegistered(PreviewCheckCommand);
}
}
