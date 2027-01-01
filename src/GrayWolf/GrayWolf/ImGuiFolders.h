#pragma once

// Settings > Folders: every path the user can choose, in one window: where it is now, Change, Open, Use default.

class LoadGamePanel;

// Shows the window from the next frame (the Settings menu's entry, ui-record's "folders" step).
void OpenFoldersWindow();

// Once a frame, whatever is shown. Panel holds the export folder (LoadGamePanel::OutputRoot).
// True when the user wants GrayWolf started again for what was changed: the shell closes, then RelaunchApp.
bool DrawFoldersWindow(LoadGamePanel& Panel);

// True once after "Free up space" deleted the previews: those the Library lists are gone.
bool TakePreviewsGone();

// This exe started again, without arguments
void RelaunchApp();
