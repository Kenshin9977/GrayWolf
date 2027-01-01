#pragma once

// What the Extract window held, kept as it changes, so that a restart (or a crash, or a power cut)
// finds it again. In %LOCALAPPDATA%\GrayWolf\session\ (GRAYWOLF_SESSION names another folder):
//   view.json          the game (its folder and reader), the asset search and its filters
//   picks-<game>.json  that game's picked assets and the one clicked last
// A file is written on a thread of its own, flushed to the disk, then renamed over the last one:
// it is whole either way. UI thread only. (SessionStore.cpp)

#include "DiskGame.h"   // DiskGame::AssetId, Selection

#include <set>
#include <string>

namespace Session
{
    struct View
    {
        std::string Folder, Reader;   // the game folder and the DiskGame's id it is read with
        std::string Query;            // By asset's search
        bool PickedOnly = false, NotedOnly = false;
        std::set<DiskGame::Kind> KindsOff;
        bool operator==(const View&) const = default;
    };

    struct Picks
    {
        DiskGame::Selection Assets;
        DiskGame::AssetId Focus;      // the asset clicked last, an empty name for none
        DiskGame::Selection Cleared;  // the picks as they were before the last "Clear", for its undo
    };

    // GRAYWOLF_SESSION is set (a hidden run keeps a session only then)
    bool Named();

    // false: none kept yet (V untouched)
    bool LoadView(View& V);
    void SaveView(const View& V);
    // the game's picks (Out left empty: none kept)
    void LoadPicks(const std::string& Game, Picks& Out);
    void SavePicks(const std::string& Game, const Picks& P);
    void Flush();   // returns once what was saved is on the disk
}
