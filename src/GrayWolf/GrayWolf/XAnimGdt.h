#pragma once

// The xanim entries of the XANIM_BIN files a run wrote, for Black Ops III's Mod Tools: each file, the
// skeleton it was posed on, its type (delta, relative...), whether it loops. Its notes are in the file.

#include <filesystem>
#include <string>

class WraithAnim;
namespace DiskGame { struct Context; struct Totals; }

namespace XAnimGdt
{
    // An XANIM_BIN written (LiveExport), on the skeleton of the model file Rig. Kept until the run ends
    void Wrote(const WraithAnim& Anim, const std::filesystem::path& File, const std::string& Rig);
    // The run's entries, as <out>/source_data/graywolf_<out folder>_anims.gdt with those an earlier export
    // here left (their files still there). Its paths take <out>/anims copied to
    // <BO3>/xanim_export/graywolf/<out folder>/anims, where mod_tools puts it
    void WriteForAnims(const DiskGame::Context& C, DiskGame::Totals& T);
    // Forgets what Wrote kept (a run's start: no other run's anims)
    void Clear();
}
