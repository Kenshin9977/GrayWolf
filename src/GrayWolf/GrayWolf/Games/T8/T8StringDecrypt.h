#pragma once

#include <cstdint>

// Black Ops 4's string cipher for every EncryptionID (T8StringDecrypt.cpp, from atian-cod-tools).
namespace T8StringDecrypt
{
    // Decrypts in place a string whose first byte is 10xxxxxx: [id][size][text] (the old ciphers)
    // or [id][text] up to its NUL (the newer ones). Returns the decrypted text inside Str; the
    // buffer must stay readable a declared size past the NUL (pad it with zeros).
    char* DecryptString(char* Str);

    // The ids whose cipher is [id][text] up to the NUL, no size byte (each byte rotated by a
    // 64-bit mixed key): only these go through DecryptString here. The
    // older, size-prefixed ones stay with GameBlackOps4::DecryptString, the decompile's versions of
    // some of them being wrong (0xA9, 0x8E compare their mask as an int: a byte equal to it comes
    // out 0, en_core_frontend "Puffer Punk" -> "Puffer").
    inline bool NulTerminated(uint8_t Id)
    {
        switch (Id)
        {
        case 0x82: case 0x84: case 0x86: case 0x89: case 0x8C: case 0x8D: case 0x8F: case 0x93:
        case 0x95: case 0x9C: case 0xA1: case 0xA5: case 0xA6: case 0xAA: case 0xAD: case 0xBE:
            return true;
        default:
            return false;
        }
    }
}
