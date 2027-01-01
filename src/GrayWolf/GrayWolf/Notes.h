#pragma once

// The user's own notes on assets, kept in %LOCALAPPDATA%\GrayWolf\notes.json (GRAYWOLF_NOTES names
// another file). A note belongs to a game, a kind and a name, so the one typed on the install
// index's row (Extract) is the one shown on its exported file (Viewport, Library).
// UI thread only. (ImGuiShell.Notes.cpp)

#include "DiskGame.h"   // DiskGame::Kind

#include <cstdint>
#include <string>

struct ImVec2;

namespace Notes
{
    struct Asset
    {
        std::string Game;       // DiskGame's id ("mw2019"), "" not known
        DiskGame::Kind Kind = DiskGame::Kind::Model;
        std::string Name;       // as the install index lists it
    };

    // The asset an exported file is: its kind as the shell numbers them (ShellUi::Item::Kind), its
    // game's folder and its name without extension
    Asset OfFile(const std::string& Path, int ShellKind, const std::string& Game, const std::string& Stem);

    // Its note, nullptr for none (the pointer holds until the next Set)
    const std::string* Find(const Asset& A);
    // Its note set; an empty one removes it
    void Set(const Asset& A, const std::string& Text);
    // Bumped when an asset gains or loses a note (a list filtered by them is made again)
    uint64_t Version();
    void Tick();    // once a frame: saved a moment after the last change
    void Flush();   // saved now, if changed

    // The note's text box, edits kept as they are typed
    void Box(const Asset& A, const ImVec2& Size);
}
