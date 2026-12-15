#include "stdafx.h"
#include "Siren.h"

#include <cwctype>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <vector>

wolff::OodleDllLoader& Siren::Loader()
{
    // never destroyed: a worker may still decode while the process ends
    static wolff::OodleDllLoader* L = new wolff::OodleDllLoader();
    return *L;
}

namespace
{
    std::mutex RefusedLock;
    std::vector<std::wstring> Refused;   // normalized, lower case, ending with a separator

    std::wstring Normal(const std::wstring& Dir)
    {
        std::error_code Ec;
        std::filesystem::path P = std::filesystem::weakly_canonical(std::filesystem::path(Dir), Ec);
        if (Ec) P = std::filesystem::path(Dir).lexically_normal();
        std::wstring S = P.make_preferred().wstring();
        for (auto& C : S) C = (wchar_t)towlower(C);
        if (S.empty() || S.back() != L'\\') S += L'\\';
        return S;
    }
}

void Siren::NeverSearch(const std::wstring& Dir)
{
    if (Dir.empty()) return;
    const std::lock_guard<std::mutex> G(RefusedLock);
    Refused.push_back(Normal(Dir));
}

void Siren::AddSearchDir(const std::wstring& Dir)
{
    if (Dir.empty()) return;
    {
        const std::wstring N = Normal(Dir);
        const std::lock_guard<std::mutex> G(RefusedLock);
        for (const auto& R : Refused)
            if (N.rfind(R, 0) == 0) return;
    }
    Loader().AddSearchDir(std::filesystem::path(Dir));
}

const wolff::OodleDecompressor* Siren::Library(Names Dlls)
{
    for (const std::string_view Name : Dlls)
        if (const wolff::OodleDecompressor* D = Loader().Find(Name)) return D;
    return nullptr;
}

uintptr_t Siren::Decompress(Names Dlls, const uint8_t* Buffer, const uintptr_t BufferSize, uint8_t* OutputBuffer, const uintptr_t OutputBufferSize)
{
    const wolff::OodleDecompressor* D = Library(Dlls);
    if (D == nullptr)
    {
        std::string Listed;
        for (const std::string_view Name : Dlls) Listed += (Listed.empty() ? "" : " or ") + std::string(Name);
        throw std::runtime_error(wolff::OodleMissing(Listed, "The game's streamed models, images and sounds"));
    }
    return (uintptr_t)D->Decompress(Buffer, BufferSize, OutputBuffer, OutputBufferSize);
}
