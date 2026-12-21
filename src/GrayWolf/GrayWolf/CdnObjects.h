#pragma once

// The image mips a game streams from its CDN and does not install (MW2019, MWIII, BO6, BO7), and
// Modern Warfare 4's cosmetic zones only its CDN holds (PackedZones.h), the films' pieces only the CDN
// holds (ZonekitZone::ExportsMovies), kept in
// %LOCALAPPDATA%\GrayWolf\cdn. Setting cdn_images: "ask" (default: the GUI asks at the first
// download and saves the answer; no GUI means off), "on", "off". GRAYWOLF_OFFLINE_IMAGES=1: no
// CDN, no xpak_cache.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace CdnObjects
{
    enum class Mode { Ask, On, Off };
    enum class Decision { Undecided, Yes, No };

    // the setting, read
    Mode Setting();
    // GRAYWOLF_OFFLINE_IMAGES=1: neither the CDN nor the game's on-demand cache
    bool Offline();
    // the CDN's URL a game's exe holds ("http://cod-assets.cdn.../pc/<build>"), empty if none
    std::string BaseInExe(const std::filesystem::path& Exe);
    // the CDN a folder's *_cdn.xpak objects come from: the URL its exe holds (<folder>-cod.exe, or
    // HQ's cod.exe above it), else by the folder, as the shipped exes say
    std::string BaseOf(const std::filesystem::path& Folder);
    // The folder of the CDN a title's transient objects (Modern Warfare 4's *_tr_cdn.xpak: whole
    // cosmetic fast files) are under: <base>/<package version>/tr/<this>/<key>_<stored size>_<framed>.
    // 32 hex digits, a 128-bit constant of the exe ("0x%08X%08X%08X%08X" of it, "0x" left out, lower
    // case), found from the code that formats it; empty when the exe holds none
    std::string TransientDirInExe(const std::filesystem::path& Exe);
    std::string TransientDirOf(const std::filesystem::path& Folder);
    // whether an object may be fetched now (Ask: the session's answer, asked of the GUI once; a
    // worker waits for it, the GUI's own thread does not and gets false until it is answered)
    bool Allowed();
    // an object the CDN holds and this run did not fetch (counted once per key)
    void NoteSkipped(uint64_t Key);
    size_t Skipped();
    // a film only the CDN holds that this run did not fetch (counted once per name): the report's films_not_downloaded
    void NoteFilmSkipped(const std::string& Name);
    size_t FilmsSkipped();

    // whether Key from Base was fetched before (kept in %LOCALAPPDATA%\GrayWolf\cdn)
    bool IsKept(const std::string& Base, uint64_t Key);

    // The object Key at Base + Path (as the game names it), its bytes as stored there: the kept
    // copy when Whole accepts it, else downloaded (kept when Whole accepts it). Nothing when not
    // Allowed (counted), or when the download fails or Whole refuses it.
    std::optional<std::vector<uint8_t>> Fetch(const std::string& Base, const std::string& Path, uint64_t Key,
                                              const std::function<bool(const std::vector<uint8_t>&)>& Whole);

    // The GUI: AttachAsker once from its thread; each frame, Question() says whether to show the
    // dialog (and for which host); Answer() settles it and saves it as the setting (on/off), so
    // it is asked once, at the first download ever.
    void AttachAsker();
    bool Question(std::string& Host);
    void Answer(bool Download);
    // The user's answer saved as the setting (on/off), as the GUI's dialog and its checkbox save
    // it; also from a run that saves no other setting (an MCP server asking through its client)
    void Remember(bool Download);

    // The consent's state machine alone (self-test): what Allowed decides, given the setting,
    // whether a GUI asks, whether the call is on the GUI's thread and the session's answer so far;
    // Ask is set when the question is to be put.
    bool Decide(Mode M, bool HasAsker, bool OnGuiThread, Decision Session, bool& Ask);
    // failures of its assertions, one line each (empty: passed)
    std::string SelfTest();
}
