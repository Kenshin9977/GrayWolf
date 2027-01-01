#pragma once

// The GUI's face of BlenderLauncher: Settings > Blender (how maps are imported) and the "Open in
// Blender" / "Re-import" buttons of an exported map. Game-agnostic: they need only the export's
// files.

#include <string>

// Inside the main menu bar: appends Blender to the Settings menu.
void DrawBlenderSettingsMenu();

// blender.exe in use (setting blender_path, else the one found; "" for none; Looking: not known yet), and the
// dialog that picks another one, answered under "blender.exe": Settings > Folders
std::string BlenderPath(bool& Looking);
// why the Blender chosen is not the one used, or that none was found; empty: nothing to say
std::string BlenderProblem();
void PickBlender(const std::string& Now);

// One map's buttons, MapFile being its .glb, its _import.py or its .blend: "Open in Blender" (the
// first time it imports the map and saves <map>.blend beside it) and, once that .blend exists,
// "Re-import". Nothing for a file that is not a map export.
void DrawOpenInBlender(const std::string& MapFile);

// The maps of an export folder (it and its maps\), each with those buttons; nothing when it
// holds none.
void DrawMapsInBlender(const std::string& Folder);
