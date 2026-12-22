// Black Ops 4: what the stage of a camo gives its three lights, for the camos whose technique set reads it ("staged"
// in CamoShaders.inc): { the camo's number, how much each is hidden (0 to 1), which of its colours (0 to 3) }. From the
// activecamoinfo script bundles of core_common (robLayer<n>_Fade, _Tint), which activecamo_shared.csc sets on the
// weapon: the camo's own stage (the first naming it in camooption), the multiplayer's where the modes differ. A camo
// of none of the rows shows its lights whole.
{ 42, { 1, 1, 1 }, { 0, 0, 0 } },   // gold, stage 1 of 3
{ 67, { 0, 1, 1 }, { 0, 0, 0 } },   // kill_counter_party_rock, stage 2 of 8
{ 166, { 0, 0, 0.956f }, { 0, 0, 0 } },   // showstopper, stage 2 of 4
{ 167, { 1, 1, 1 }, { 0, 0, 0 } },   // headshot, stage 2 of 4
{ 169, { 1, 1, 1 }, { 0, 0, 0 } },   // rapid_kills, stage 2 of 6
{ 170, { 0, 1, 1 }, { 0, 0, 0 } },   // kill_counter, stage 2 of 8
{ 172, { 1, 1, 1 }, { 0, 0, 0 } },   // objective_kills, stage 2 of 7
{ 183, { 0, 0, 1 }, { 0, 0, 0 } },   // showstopper, stage 3 of 4
{ 184, { 0, 0, 1 }, { 0, 0, 0 } },   // showstopper, stage 4 of 4
{ 191, { 0, 0, 0 }, { 1, 1, 1 } },   // darkmatter, stage 3 of 7
{ 196, { 1, 1, 1 }, { 0, 0, 0 } },   // gold, stage 1 of 3
{ 197, { 0, 0, 0 }, { 3, 3, 3 } },   // diamond, stage 2 of 7
{ 199, { 0, 0, 0 }, { 0, 0, 1 } },   // rapid_kills, stage 6 of 6
{ 200, { 1, 1, 1 }, { 0, 0, 0 } },   // objective_kills, stage 5 of 7
{ 207, { 0, 0, 0 }, { 1, 1, 1 } },   // take_it_personally, stage 3 of 6
{ 208, { 0, 0, 0 }, { 2, 2, 2 } },   // take_it_personally, stage 4 of 6
{ 209, { 0, 0, 0 }, { 3, 3, 3 } },   // take_it_personally, stage 5 of 6
{ 210, { 0, 0, 0 }, { 1, 1, 1 } },   // take_it_personally, stage 6 of 6
{ 323, { 0, 1, 1 }, { 0, 0, 0 } },   // sig_sniper_fastrechamber_western, stage 2 of 3
{ 327, { 1, 1, 0 }, { 0, 0, 0 } },   // sig_pistol_revolver_cyberpunk, stage 1 of 3
{ 329, { 0, 1, 1 }, { 0, 0, 0 } },   // sig_pistol_revolver_cyberpunk, stage 3 of 3
{ 330, { 1, 1, 1 }, { 0, 0, 0 } },   // gold_classic, stage 1 of 1
{ 334, { 0, 1, 1 }, { 0, 0, 0 } },   // sig_sniper_fastrechamber_western, stage 3 of 3
{ 337, { 0, 0, 0 }, { 1, 1, 1 } },   // sig_ar_standard_adventure, stage 2 of 3
{ 338, { 0, 0, 0 }, { 2, 2, 2 } },   // sig_ar_standard_adventure, stage 3 of 3
{ 343, { 0, 0, 0 }, { 2, 2, 2 } },   // sig_ar_accurate_postapocalyptic, stage 3 of 3
{ 389, { 0, 0, 0 }, { 0, 2, 2 } },   // fast_direct_action_kills_symbiosis, stage 4 of 5
