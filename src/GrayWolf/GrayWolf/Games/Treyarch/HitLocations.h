#pragma once

// A bone's hit location (the xmodel's part classification byte) by number, named as Black Ops III's
// locdmgtable names them. The order is the models' own: the bones each value is on (j_head 2, j_neck 3,
// j_shoulder_ri 7, j_shoulder_le 8, j_ball_le 18, tag_weapon_right 19).
namespace Treyarch
{
    inline constexpr const char* HitLocations[] = {
        "none", "helmet", "head", "neck", "torso_upper", "torso_mid", "torso_lower",
        "right_arm_upper", "left_arm_upper", "right_arm_lower", "left_arm_lower", "right_hand", "left_hand",
        "right_leg_upper", "left_leg_upper", "right_leg_lower", "left_leg_lower", "right_foot", "left_foot", "gun"
    };
}
