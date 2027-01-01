#pragma once

// The string cipher of Cold War and Modern Warfare 2019: a zone string's text encrypted as
// [id 0x80-0xBF][b1][n][n - 1 bytes]. The game's DecryptString is, for every cipher the zones use, a
// byte map per position (rol(c ^ k, r)), tabulated from the decrypted exe into the profile's
// strings.cipher.txt. They are not shipped with GrayWolf: a user's comes from the tables published
// apart for each build (wolff::GetStringTable, kept when a sample of the zones checks), else from a
// table rebuilt from the install's own zones (CipherFit.h, DiskGame.Cipher.cpp).

#include <memory>
#include <string>

namespace StringCipher
{
    struct Table;
    // The table in Dir (a zonekit profile's folder), read once per folder, else the one fetched for
    // the install's build (UseFetched), else the one rebuilt for it (UseRebuilt); nullptr (and why)
    // when there is none
    const Table* Load(const std::string& Dir, std::string& Error);
    // Whether Dir holds its own table (the exe-made strings.cipher.txt, which wins)
    bool HasOwn(const std::string& Dir);
    // Whether Load gives an exe-made table for Dir: its own, or the one fetched for the build
    // (not one rebuilt from the zones, whose texts may be wrong)
    bool Exact(const std::string& Dir);
    // A table file (strings.cipher.txt's format), nullptr and why when it does not read
    std::shared_ptr<const Table> ReadFile(const std::string& Path, std::string& Error);
    // The same from its text (What names it in an error)
    std::shared_ptr<const Table> ReadText(const std::string& Text, const std::string& What, std::string& Error);
    // The table Load gives for Dir when Dir has none of its own: the build's published one
    // (UseFetched), else one rebuilt from the zones (UseRebuilt); nullptr: none again
    void UseFetched(const std::string& Dir, std::shared_ptr<const Table> T);
    void UseRebuilt(const std::string& Dir, std::shared_ptr<const Table> T);
    // A string's text: decrypted when it starts with a cipher the table knows, as it is when it is
    // not encrypted; false when it is encrypted with no cipher known (Text left as it was). Sure:
    // false when a byte went through a cell of a rebuilt table no checked string proves (a guess:
    // the letter may be wrong), true otherwise
    bool Decrypt(const Table* Cipher, const std::string& Raw, std::string& Text, bool* Sure = nullptr);
    // A localized text of a table rebuilt from the zones, kept only when it is sure: every byte
    // through a proven cell and its hash checking (an accented text, whose hash the game takes
    // its own way, on its cells alone). A text the table is exact for is always kept.
    bool Trusted(const std::string& Raw, const std::string& Text, bool Sure);
    // Whether an encrypted string's b1 is its decrypted text's hash (bits 32-39 of FNV-1a 64 of the
    // lower-case text, CipherFit.h; not Cold War's): a text a table rebuilt from the zones got wrong
    // fails it but one time in 256. True for a string that is not encrypted.
    bool HashChecks(const std::string& Raw, const std::string& Text);
}
