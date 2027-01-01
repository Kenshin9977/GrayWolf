#pragma once

// Small helpers the shell's windows share: ImGui text-buffer chores (the file dialogs are UiAsync's).

#include <string>
#include <vector>

// Writes Value into a fixed ImGui text buffer, truncating rather than overflowing.
void SetBuf(char* Buf, size_t Size, const std::string& Value);

// A folder as the user should see it: a relative one is resolved from the exe's folder, which is
// where the app writes it (not the working directory, which depends on how it was launched).
std::string AbsoluteFolder(const std::string& Folder);

// Case-insensitive substring search, for the name-filter boxes.
bool ContainsNoCase(const std::string& Haystack, const char* Needle);

// Dir in Explorer, made first when it is not there yet
void ShowFolder(const std::string& Dir);

// Before an item Width wide: on the line of the last one when it fits there, else on the next
void SameLineIfRoom(float Width);

// A setting's value, at the settings' width: a combo whose text is whole in its tooltip when it is cut. As ImGui::BeginCombo.
bool BeginValueCombo(const char* Id, const std::string& Value, int Flags = 0);
// The width of a setting's combo, from where it is drawn
float ValueComboWidth();
#ifdef GW_UI_TESTS
// The combos drawn in the last frames whose text is cut, for ui-test's layout check
struct CutCombo { std::string Window, Text; float Over, Left, Top, Right, Bottom; int Frame; };
std::vector<CutCombo>& CutCombos();
#endif

// Before a dialog's last row, of Count buttons Width wide each: put in its middle
void CentreButtons(int Count, float Width);

// A sentence that says what does not work, in orange, wrapped
void DrawWarning(std::string Text);

// The downloads folder (CdnObjects::Dir): the button that picks another one, the one back to the
// default, the folder, and under them why it cannot be written, if so (false then). Drawn in the
// download question and beside the export formats' "Full-size images" box; the folder picked is
// taken by TakePickedCdnFolder, once a frame whatever is drawn.
bool CdnFolderRow();
void TakePickedCdnFolder();

// The temporary files' folder picked in Settings > Folders, likewise
void TakePickedTempFolder();
