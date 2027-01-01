#pragma once

// The folder of the temporary files: the setting temp_dir, or --temp-dir for one run; empty: the
// system's. Everything (Wolff and the programs GrayWolf starts included) asks Windows for it, so the
// folder chosen is given to this process as its TMP and TEMP, once, at its start: one chosen later is
// used from the next start, and what the old one holds stays there.

#include <string>

namespace TempFolder
{
    // Once, after the settings are loaded and before anything asks for a temporary folder. ThisRun:
    // --temp-dir (from the working directory when relative), empty: the setting. A folder that cannot
    // be used leaves the system's in use, and Problem says so; the setting stays.
    void Start(const std::string& ThisRun);
    // why this run does not use the folder chosen, a sentence; empty: it does
    std::string Problem();
    // that as a report's lines (temp_dir_problem=, warning); empty when there is none
    std::string ReportLines();

    // The folder chosen, UTF-8, and whether it is the system's
    std::string Dir();
    bool DefaultDir();
    // The user's choice, saved (empty: the system's)
    void ChooseDir(const std::string& Utf8Dir);
    // Another folder was chosen since the start: used once GrayWolf is started again
    bool NeedsRestart();
    // why the folder chosen could not be used, a sentence; empty: it could. Looks at the disk: not
    // for the GUI's thread
    std::string DirProblem();
    // what to say under it, DirProblem's answer given: why this run does not use it, why it could not
    // be used, or that it is used from the next start; empty: nothing
    std::string Note(const std::string& DirProblem);
}
