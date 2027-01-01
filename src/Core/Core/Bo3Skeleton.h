#pragma once

#include <string>
#include <vector>

class WraithModel;

// A character's skeleton in Black Ops III's bone axes. Infinity Ward's and Sledgehammer's rigs name their
// bones as Black Ops III does, on other axes: every limb's X towards its child, where Black Ops III mirrors
// the right side (X away from it) and turns the spine, the head and the thighs half a turn about X. An anim
// holds its bones' local rotations as they are: a stock Black Ops III anim (a window, a traversal, a
// ragdoll) breaks a model on those axes, and plays on this one.
//
// Each bone's turn is a constant half turn (or none), measured between WWII's zom_sprinter_base and the mod
// tools' c_zom_der_zombie_body1: what is left between the two bind poses is their stance (2 to 10 degrees,
// 15 at the clavicles). A bone Black Ops III does not have, between two it has (pelvis, back_low...), lies
// as its parent: the stock anims do not key it.
namespace Bo3Skeleton
{
    struct Turn
    {
        std::string Bone;
        double Rotation[4] = { 0, 0, 0, 1 };   // x, y, z, w: the new world rotation = the game's * it
    };

    // The bones turned, the model's bones and local transforms moved to their new axes (the vertices stay);
    // empty, the model untouched: it is on Black Ops III's axes already, or no character.
    std::vector<Turn> Apply(WraithModel& Model);

    // A turn as a comment line of an XMODEL_BIN, where the XANIM_BIN writer finds it: an anim written on
    // that model reads its keys on the game's axes and writes them on these
    std::string Comment(const Turn& T);
    bool FromComment(const std::string& Line, Turn& Out);

    std::string SelfTest();   // the failures, a line each
}
