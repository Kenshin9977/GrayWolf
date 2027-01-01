#pragma once

// The models the game attaches to a model when it spawns (a boss's armour plates, an armoured zombie's
// helmet, a three-headed beast's heads), as its data says: the xmodel names its scriptable, whose parts
// each have states (intact, damaged, destroyed), whose events attach a model. The broken-off debris is
// another event's (a model thrown), so it is never one of them, and a variant names its own scriptable.
// The engines since Modern Warfare 2019 hold them alike; the layouts below are those read and checked.
// Detail: graywolf-tools/docs/games/BO6.md

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace IwPieces
{
    struct Layout
    {
        int64_t Scriptable;                       // the xmodel's pointer to its scriptable
        int64_t PartCount, Parts, PartSize;       // scriptable: u8 count, pointer, a part's size
        int64_t StateCount, States, StateSize;    // part: u32 count, pointer, a state's size (its name's hash at 0)
        int64_t EventCount, Events, EventSize;    // state: u32 count, pointer, an event's size
        int64_t Type, TypeSize;                   // event: its type (u16 or u32)
        int64_t Data;                             // event: its type's fields, or the pointer to them
        bool Inline;                              // Data: the fields themselves
        uint32_t Attach;                          // the type attaching a model
        int64_t Tag, Model;                       // that event's fields: the tag's text pointer, the xmodel
    };
    extern const Layout BlackOps6, BlackOps6Campaign, BlackOps7, ModernWarfare3, ModernWarfare3Campaign;

    struct Piece
    {
        uint64_t Model = 0;   // the xmodel's address, or the hash of one another zone holds
        std::string Tag;      // the body's bone it hangs from; "": its own root bone's
    };
    // The bytes at an address (N of them), nullptr outside what is served
    using Locate = std::function<const uint8_t*(uint64_t Address, uint64_t N)>;
    // The pieces the model at address Model wears, intact, each once; none when it has no scriptable here.
    // A part shows its first state's models. One whose first state is "off", or attaches none (a head the
    // game's script turns on), shows the first state that does, unless it hangs from a named tag: that is
    // a thing held for a moment (a soldier's armour plate, a stim).
    // None for a model its own scriptable attaches: it is a piece (a beast's head), not the body
    std::vector<Piece> Of(const Layout& L, const Locate& At, uint64_t Model);
    // The pieces' tests, for self-test: what failed, "" when none
    std::string SelfTest();
}
