#pragma once

// Small helpers the shell's windows share: ImGui text-buffer chores (the file dialogs are UiAsync's).

#include <string>

// Writes Value into a fixed ImGui text buffer, truncating rather than overflowing.
void SetBuf(char* Buf, size_t Size, const std::string& Value);

// A folder as the user should see it: a relative one is resolved from the exe's folder, which is
// where the app writes it (not the working directory, which depends on how it was launched).
std::string AbsoluteFolder(const std::string& Folder);

// Case-insensitive substring search, for the name-filter boxes.
bool ContainsNoCase(const std::string& Haystack, const char* Needle);

// The downloads folder (CdnObjects::Dir): the button that picks another one, the one back to the
// default, the folder, and under them why it cannot be written, if so (false then). Drawn in the
// download question and beside the export formats' "Full-size images" box; the folder picked is
// taken by TakePickedCdnFolder, once a frame whatever is drawn.
bool CdnFolderRow();
void TakePickedCdnFolder();

// The temporary files' folder (TempFolder.h) the same way, used from the next start, and the box of
// their cleanup (setting temp_cleanup). Drawn under the downloads folder and in Settings > Temporary files.
void TempFolderRow();
void TakePickedTempFolder();
